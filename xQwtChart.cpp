// ***************************************************************
//  xQwtChart   version:  1.0   -  date:  2025/08/13
//  -------------------------------------------------------------
//  Yongming Wang(wangym@gmail.com)
//  -------------------------------------------------------------
//  This file is a part of project libQTExt.
//  Copyright (C) 2025 - All Rights Reserved
// ***************************************************************
//
// ***************************************************************
#include "xQwtChart.h"

#include <qwt_plot_curve.h>
#include <qwt_scale_engine.h>
#include <qwt_scale_map.h>
#include <qwt_scale_widget.h>
#include <qwt_series_data.h>

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QStack>
#include <QPen>
#include <QTimer>
#include <QToolTip>

#include <algorithm>
#include <functional>
#include <limits>
#include <memory>

namespace {

// 临时关闭 QwtPlot::autoReplot()，避免批量的 setAxisScale / setAxisAutoScale / setAxisTitle /
// itemChanged 等 Qwt setter 在调用方中途触发同步 replot() -> scalesChanged()（进而销毁缩放器或触发二次重绘）。
class AutoReplotGuard {
  public:
    explicit AutoReplotGuard(QwtPlot* plot)
        : m_plot(plot), m_wasAuto(plot ? plot->autoReplot() : false) {
        if (m_plot && m_wasAuto) {
            m_plot->setAutoReplot(false);
        }
    }
    ~AutoReplotGuard() { restore(); }

    void restore() {
        if (m_restored) return;
        m_restored = true;
        if (m_plot && m_wasAuto) {
            m_plot->setAutoReplot(true);
        }
    }

    bool wasAutoReplot() const { return m_wasAuto; }

  private:
    QPointer<QwtPlot> m_plot;
    bool m_wasAuto = false;
    bool m_restored = false;
};

constexpr const char kQueuedZoomReplotProp[] = "_xQwtZoomerQueuedReplot";

void clearQueuedPlotReplot(QwtPlot* plt) {
    if (plt && plt->property(kQueuedZoomReplotProp).toBool()) {
        plt->setProperty(kQueuedZoomReplotProp, false);
    }
}

// 当缩放经由未包装的 Qwt 基类公开非虚入口（如 setZoomStack / setZoomBase(QRectF) / moveTo / moveBy）
// 进入 XAxisOnlyZoomer::rescale() 时，将 replot() 去重排队到事件循环，确保所有非虚 Qwt 基类栈帧
// 完全退栈后再触发 scalesChanged()，消除基类继续访问 m_data 引发的 UAF（LQ-R4-01）。
void scheduleDeferredPlotReplot(QwtPlot* plt) {
    if (!plt) return;
    if (plt->property(kQueuedZoomReplotProp).toBool()) return;
    plt->setProperty(kQueuedZoomReplotProp, true);
    QPointer<QwtPlot> pltGuard(plt);
    QMetaObject::invokeMethod(
        plt,
        [pltGuard]() {
            if (!pltGuard || !pltGuard->property(kQueuedZoomReplotProp).toBool()) return;
            pltGuard->setProperty(kQueuedZoomReplotProp, false);
            pltGuard->replot();
        },
        Qt::QueuedConnection);
}

// 在 XAxisOnlyZoomer 执行 QwtPlotZoomer::zoom() / end() / KeyPress 基类路径期间暂存 rescale() 的
// replot() 以及待发 xAxisZoomed() 通知，待最外层基类全部退栈后再按严格顺序执行：
//   (1) 单次同步 plt->replot()（触发 scalesChanged()）；
//   (2) 检查 QPointer<XAxisOnlyZoomer> 仍存活后才发出 xAxisZoomed()（LQ-R3-01 / LQ-R4-02）。
class ZoomReplotDeferScope {
  public:
    explicit ZoomReplotDeferScope(XAxisOnlyZoomer* zoomer)
        : m_zoomer(zoomer), m_prev(s_top) {
        s_top = this;
    }
    ~ZoomReplotDeferScope() { flush(); }

    void requestXAxisZoomed() { m_pendingXAxisZoomed = true; }

    bool flush() {
        if (m_flushed) return !m_zoomer.isNull();
        m_flushed = true;
        if (s_top == this) {
            s_top = m_prev;
        } else {
            for (auto* cur = s_top; cur; cur = cur->m_prev) {
                if (cur->m_prev == this) {
                    cur->m_prev = m_prev;
                    break;
                }
            }
        }
        if (ZoomReplotDeferScope* outer = findActiveFor(m_zoomer.data())) {
            if (m_pendingPlot) {
                outer->m_pendingPlot = m_pendingPlot;
            }
            if (m_pendingXAxisZoomed) {
                outer->m_pendingXAxisZoomed = true;
            }
            return !m_zoomer.isNull();
        }
        if (m_pendingPlot) {
            QPointer<QwtPlot> plt = m_pendingPlot;
            m_pendingPlot = nullptr;
            if (plt) {
                clearQueuedPlotReplot(plt);
                plt->replot();
            }
        }
        if (m_pendingXAxisZoomed && m_zoomer) {
            m_pendingXAxisZoomed = false;
            emit m_zoomer->xAxisZoomed(m_zoomer->zoomRect());
        }
        return !m_zoomer.isNull();
    }

    static bool deferReplotIfActive(const XAxisOnlyZoomer* zoomer, QwtPlot* plt) {
        if (!zoomer || !plt) return false;
        if (ZoomReplotDeferScope* scope = findActiveFor(zoomer)) {
            scope->m_pendingPlot = plt;
            return true;
        }
        return false;
    }

  private:
    static ZoomReplotDeferScope* findActiveFor(const XAxisOnlyZoomer* zoomer) {
        if (!zoomer) return nullptr;
        for (auto* cur = s_top; cur; cur = cur->m_prev) {
            if (cur->m_zoomer.data() == zoomer) {
                return cur;
            }
        }
        return nullptr;
    }

    QPointer<XAxisOnlyZoomer> m_zoomer;
    QPointer<QwtPlot> m_pendingPlot;
    ZoomReplotDeferScope* m_prev = nullptr;
    bool m_pendingXAxisZoomed = false;
    bool m_flushed = false;
    static inline ZoomReplotDeferScope* s_top = nullptr;
};

// 按量程画曲线时包在原数据外面的代理: 读点时把 y 换算成量程百分比, 原数据不复制。
// 持有原数据, 析构时一并删除 (曲线删掉或换数据时随代理一起走)。
class xScaledSeriesData : public QwtSeriesData<QPointF> {
  public:
    xScaledSeriesData(QwtSeriesData<QPointF>* original, const xValueRange& range)
        : m_original(original), m_range(range) {}
    ~xScaledSeriesData() override { delete m_original; }

    size_t size() const override { return m_original ? m_original->size() : 0; }

    QPointF sample(size_t i) const override {
        const QPointF p = m_original->sample(i);
        return QPointF(p.x(), m_range.toPercent(p.y()));
    }

    QRectF boundingRect() const override {
        if (!m_original) return QRectF(1.0, 1.0, -2.0, -2.0);   // 与 Qwt 的空数据约定一致
        const QRectF r = m_original->boundingRect();
        if (r.width() < 0.0 || r.height() < 0.0) return r;
        const double y0 = m_range.toPercent(r.top());
        const double y1 = m_range.toPercent(r.bottom());
        return QRectF(QPointF(r.left(), std::min(y0, y1)), QPointF(r.right(), std::max(y0, y1)));
    }

    const QwtSeriesData<QPointF>* original() const { return m_original; }
    QwtSeriesData<QPointF>* takeOriginal() {
        QwtSeriesData<QPointF>* original = m_original;
        m_original = nullptr;
        return original;
    }
    void setRange(const xValueRange& range) { m_range = range; }

  private:
    QwtSeriesData<QPointF>* m_original;
    xValueRange m_range;
};

// 由曲线原数据 (包了代理就取代理里的原数据) 的纵向范围算出的自动量程
xValueRange autoRange(const QwtPlotCurve* curve) {
    const QwtSeriesData<QPointF>* data = curve->data();
    if (const auto* scaled = dynamic_cast<const xScaledSeriesData*>(data)) data = scaled->original();
    if (!data) return {};
    const QRectF r = data->boundingRect();
    if (r.width() < 0.0 || r.height() < 0.0) return {};
    return xValueRange::fromData(r.top(), r.bottom());
}

// 坐标轴两端的拖动把手要做什么, 由使用方给 (纵轴: xQwtCurveScaling; 横轴: XAxisOnlyZoomer)
struct xBoundHandlesTarget {
    std::function<void()> begin;                 // 按住把手, 开始拖之前 (可空)
    std::function<void(double, double)> set;     // 拖动中实时设这条轴的 (下界, 上界)
    std::function<void()> end;                   // 真的拖动过, 松手之后 (可空)
    std::function<void()> reset;                 // 双击这条轴
};

// 坐标轴上下界 (横轴为左右界) 的拖动把手: 叠在轴控件 (QwtScaleWidget) 上的透明子控件, 两端各画一个
// 指向画布的小三角。按住把手沿轴拖, 三角跟着鼠标走, 那一界随之实时改、画图区跟着变, 并提示当前
// 界值 (日期轴显示成日期时间); 松手后三角回到轴端 (新界值所在处)。只点不拖不改。双击轴恢复。
// 界值一直按按下时的刻度映射换算, 轴边拖边变也不会反过来带偏鼠标对应的值。
class xScaleBoundHandles : public QWidget {
  public:
    xScaleBoundHandles(QwtScaleWidget* axis, xBoundHandlesTarget target)
        : QWidget(axis), m_axis(axis), m_target(std::move(target)) {
        setMouseTracking(true);   // 悬停在把手上换成沿轴拖动的光标
        setGeometry(axis->rect());
        axis->installEventFilter(this);
        connect(axis, &QwtScaleWidget::scaleDivChanged, this, qOverload<>(&QWidget::update));
        show();
    }

    ~xScaleBoundHandles() override {
        if (m_axis) {
            m_axis->removeEventFilter(this);
        }
    }

    // Safely detach and retire this handle widget even when invoked synchronously from inside one
    // of its own target callbacks (e.g. a yBoundsEdited/yBoundsReset slot destroying the scaler).
    void retire() {
        if (m_retired) return;
        m_retired = true;
        m_drag = None;
        m_hover = None;
        m_moved = false;
        m_target = {};
        if (m_axis) {
            m_axis->removeEventFilter(this);
            disconnect(m_axis, nullptr, this, nullptr);
        }
        QToolTip::hideText();
        hide();
        setEnabled(false);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setParent(nullptr);
        if (m_inCallback > 0) {
            deleteLater();
        } else {
            delete this;
        }
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        // 先看事件类型、只比指针: 轴控件析构时也会收到事件
        if (m_retired || !m_axis) return QWidget::eventFilter(watched, event);
        if (event->type() == QEvent::Resize && watched == m_axis) setGeometry(m_axis->rect());
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent*) override {
        if (m_retired || !m_axis) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        const double extent = vertical() ? height() : width();
        for (Handle h : {Lower, Upper}) {
            const bool active = h == m_drag || h == m_hover;
            p.setBrush(QColor(0x2f, 0x6b, 0xed, active ? 255 : 160));
            // 拖着的那个画在鼠标处 (拖出控件就停在边上)
            const double t = h == m_drag ? std::clamp(m_dragPos, 0.0, extent) : endPos(h);
            p.drawPolygon(triangle(t));
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (m_retired || !m_axis) return;
        m_drag = event->button() == Qt::LeftButton ? handleAt(event->position()) : None;
        if (m_drag == None) {
            QWidget::mousePressEvent(event);
            return;
        }
        m_map = m_axis->scaleDraw()->scaleMap();
        const QwtInterval iv = m_axis->scaleDraw()->scaleDiv().interval().normalized();
        m_lower = iv.minValue();
        m_upper = iv.maxValue();
        m_pressPos = along(event->position());
        m_dragPos = endPos(m_drag);
        m_moved = false;
        if (m_target.begin) {
            QPointer<xScaleBoundHandles> self(this);
            auto beginFn = m_target.begin;
            ++m_inCallback;
            beginFn();
            if (!self) return;
            --self->m_inCallback;
            if (self->m_retired || !self->m_axis) return;
        }
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (m_retired || !m_axis) return;
        if (m_drag == None) {
            const Handle h = handleAt(event->position());
            if (h != m_hover) {
                m_hover = h;
                if (h == None)
                    unsetCursor();
                else
                    setCursor(vertical() ? Qt::SizeVerCursor : Qt::SizeHorCursor);
                update();
            }
            return;
        }
        // 三角跟着鼠标, 轴和画图区实时跟着改
        const double pos = along(event->position());
        const double value = draggedValue(m_drag, pos);
        m_dragPos = m_map.transform(value);
        update();
        if (!applyDrag(m_drag, pos)) return;
        QToolTip::showText(event->globalPosition().toPoint(), valueText(value), this);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (m_retired || !m_axis) return;
        if (m_drag == None) {
            QWidget::mouseReleaseEvent(event);
            return;
        }
        QPointer<xScaleBoundHandles> self(this);
        if (!applyDrag(m_drag, along(event->position()))) return;
        if (!self || self->m_retired) return;
        const bool moved = m_moved;
        m_drag = None;   // 三角回到轴端
        QToolTip::hideText();
        update();
        if (moved && m_target.end) {
            auto endFn = m_target.end;
            ++m_inCallback;
            endFn();
            if (self) --self->m_inCallback;
        }
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (m_retired || !m_axis) return;
        if (event->button() == Qt::LeftButton && m_target.reset) {
            QPointer<xScaleBoundHandles> self(this);
            auto resetFn = m_target.reset;
            ++m_inCallback;
            resetFn();
            if (self) --self->m_inCallback;
        }
    }

    void leaveEvent(QEvent* event) override {
        if (m_retired) return;
        if (m_hover != None) {
            m_hover = None;
            unsetCursor();
            update();
        }
        QWidget::leaveEvent(event);
    }

  private:
    enum Handle { None, Lower, Upper };

    bool vertical() const { return m_axis && m_axis->scaleDraw()->orientation() == Qt::Vertical; }
    double along(const QPointF& p) const { return vertical() ? p.y() : p.x(); }

    // 把手在控件里沿轴的坐标: 轴那一端的位置
    double endPos(Handle h) const {
        if (!m_axis) return 0.0;
        const QwtInterval iv = m_axis->scaleDraw()->scaleDiv().interval().normalized();
        return m_axis->scaleDraw()->scaleMap().transform(h == Upper ? iv.maxValue() : iv.minValue());
    }

    Handle handleAt(const QPointF& p) const {
        for (Handle h : {Upper, Lower})
            if (std::abs(along(p) - endPos(h)) <= 7.0) return h;
        return None;
    }

    // 鼠标沿轴坐标对应的、正在拖的那一界的新值: 上界始终比下界大出原跨度的 1%, 拖不反
    double draggedValue(Handle h, double pos) const {
        const double value = m_map.invTransform(pos);
        const double min_span = (m_upper - m_lower) * 0.01;
        return h == Upper ? std::max(value, m_lower + min_span) : std::min(value, m_upper - min_span);
    }

    // 把拖到 pos 处的界值设上去; 离按下处不到 2 像素算没拖, 不改。返回 false 表示回调期间已退役/销毁。
    bool applyDrag(Handle h, double pos) {
        if (std::abs(pos - m_pressPos) < 2.0) return true;
        m_moved = true;
        if (!m_target.set) return true;
        const double value = draggedValue(h, pos);
        const double nextLower = (h == Upper) ? m_lower : value;
        const double nextUpper = (h == Upper) ? value : m_upper;
        QPointer<xScaleBoundHandles> self(this);
        auto setFn = m_target.set;
        ++m_inCallback;
        setFn(nextLower, nextUpper);
        if (!self) return false;
        --self->m_inCallback;
        return !self->m_retired && self->m_axis != nullptr;
    }

    // 提示文字: 日期轴 (Qwt 毫秒) 显示成日期时间, 其他按数值
    QString valueText(double value) const {
        if (m_axis) {
            if (const auto* date = dynamic_cast<const QwtDateScaleDraw*>(m_axis->scaleDraw()))
                return date->toDateTime(value).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        }
        return QString::number(value, 'g', 6);
    }

    // 尖端顶在刻度主干上、指向画布的小三角; t 是沿轴的坐标
    QPolygonF triangle(double t) const {
        if (!m_axis) return {};
        const QPointF bb = m_axis->scaleDraw()->pos();
        switch (m_axis->alignment()) {
        case QwtScaleDraw::LeftScale:     // 主干在右边, 画布在右
            return QPolygonF{QPointF(bb.x() - 10.0, t - 5.5), QPointF(bb.x() - 10.0, t + 5.5), QPointF(bb.x() - 1.0, t)};
        case QwtScaleDraw::RightScale:    // 主干在左边, 画布在左
            return QPolygonF{QPointF(bb.x() + 10.0, t - 5.5), QPointF(bb.x() + 10.0, t + 5.5), QPointF(bb.x() + 1.0, t)};
        case QwtScaleDraw::TopScale:      // 主干在下边, 画布在下
            return QPolygonF{QPointF(t - 5.5, bb.y() - 10.0), QPointF(t + 5.5, bb.y() - 10.0), QPointF(t, bb.y() - 1.0)};
        case QwtScaleDraw::BottomScale:   // 主干在上边, 画布在上
        default:
            return QPolygonF{QPointF(t - 5.5, bb.y() + 10.0), QPointF(t + 5.5, bb.y() + 10.0), QPointF(t, bb.y() + 1.0)};
        }
    }

    QPointer<QwtScaleWidget> m_axis;
    xBoundHandlesTarget m_target;
    Handle m_drag = None;
    Handle m_hover = None;
    QwtScaleMap m_map;   // 按下时的刻度映射
    double m_lower = 0.0;
    double m_upper = 1.0;
    double m_pressPos = 0.0;   // 按下时鼠标沿轴的坐标
    double m_dragPos = 0.0;    // 拖着的三角现在画在哪
    bool m_moved = false;      // 这次按下后真的拖动过
    int m_inCallback = 0;      // 正在执行外部目标回调的嵌套深度
    bool m_retired = false;    // 已退役 (等待回调退栈后析构)
};

}  // namespace

void xQwtPlot::replot() {
    QwtPlot::replot();

    emit scalesChanged();
}

///////////////////////////////////////////////////////////////////////////////////////////////////

XAxisOnlyZoomer::XAxisOnlyZoomer(QWidget* canvas) : QwtPlotZoomer(canvas) {
    // Only allow X-axis selection
    setRubberBandPen(QPen(Qt::blue, 1, Qt::DashLine));
    setTrackerPen(QPen(Qt::blue));
    // 禁用右键复位 (Qwt 的右键退回构造时的缩放起点); 要右键恢复全图用 setResetTriggers(RightClick)
    setMousePattern(QwtEventPattern::MouseSelect2, Qt::NoButton);
}

void XAxisOnlyZoomer::setResetTriggers(ResetTriggers triggers, int key) {
    m_resetTriggers = triggers;
    m_resetKey = key;
}

void XAxisOnlyZoomer::resetToFullView() {
    QPointer<QwtPlot> plt(plot());
    if (!plt) return;
    QPointer<XAxisOnlyZoomer> self(this);
    // 正拖着框选时 (例如拖到一半按了 Esc / 右键) 先取消这次选择, 否则松开左键时
    // 这个框会按恢复后的刻度再放大一次
    reset();
    if (!self || !plt) return;
    {
        AutoReplotGuard guard(plt);
        // 横轴交回自动范围按全部数据重算, 再以此为缩放起点; 纵轴 (自动 / 固定) 一概不动。
        // 先 updateAxes() 再 setZoomBase(false)，避免 QwtPlotZoomer::setZoomBase(true)
        // 先调用 replot()（触发 scalesChanged 同步销毁本对象）后再访问已释放的 m_data->zoomStack。
        plt->setAxisAutoScale(xAxis(), true);
        plt->updateAxes();
        if (!self || !plt) return;
        setZoomBase(false);
        if (!self || !plt) return;
    }
    clearQueuedPlotReplot(plt);
    plt->replot();
    if (!self) return;
    emit resetRequested();
}

void XAxisOnlyZoomer::setXBoundHandles(bool on) {
    if (on == (m_xHandles != nullptr)) return;
    if (!on) {
        if (auto* handles = static_cast<xScaleBoundHandles*>(m_xHandles.data())) {
            m_xHandles = nullptr;
            handles->retire();
        }
        return;
    }
    QwtPlot* plt = plot();
    if (!plt) return;
    QPointer<XAxisOnlyZoomer> self(this);
    xBoundHandlesTarget target;
    target.begin = [self]() {
        if (!self) return;
        // 同 end(): 打开了恢复全图时, 在缩放起点上开始改动前先把起点更新成当前视图
        if (self->m_resetTriggers.toInt() != 0 && self->zoomRectIndex() == 0) {
            self->setZoomBase(false);
        }
    };
    target.set = [self](double lower, double upper) {
        if (!self) return;
        QPointer<QwtPlot> p(self->plot());
        if (!p) return;
        {
            AutoReplotGuard guard(p);
            p->setAxisScale(self->xAxis(), lower, upper);
        }
        if (p) {
            p->replot();
        }
    };
    target.end = [self]() {
        if (!self) return;
        // 拖完记进缩放记录, 中键 / 减号可退回拖之前的范围
        QwtPlot* p = self->plot();
        if (!p) return;
        const QwtInterval iv = p->axisInterval(self->xAxis()).normalized();
        QRectF rect = self->zoomRect();
        rect.setLeft(iv.minValue());
        rect.setRight(iv.maxValue());
        self->zoom(rect);
        if (!self) return;
        emit self->xAxisZoomed(self->zoomRect());
    };
    target.reset = [self]() {
        if (!self) return;
        self->resetToFullView();
    };
    auto* handles = new xScaleBoundHandles(plt->axisWidget(xAxis()), std::move(target));
    m_xHandles = handles;
    QPointer<xScaleBoundHandles> handlePtr(handles);
    connect(this, &QObject::destroyed, handles, [handlePtr]() {
        if (handlePtr) {
            handlePtr->retire();
        }
    });
}

bool XAxisOnlyZoomer::eventFilter(QObject* object, QEvent* event) {
    if (m_resetTriggers.testFlag(ResetTrigger::KeyPress) && object == parentWidget() &&
        event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == m_resetKey) {
        resetToFullView();
        return true;   // 吃掉, 例如 Esc 不再传给外层弹窗把它关掉
    }
    if (object == parentWidget() && event && event->type() == QEvent::KeyPress) {
        // QwtPlotZoomer::widgetKeyPressEvent() 在 zoom(-1/+1/0) 后仍会调用
        // QwtPlotPicker::widgetKeyPressEvent(ke)，因此延后重绘至基类事件处理退栈。
        ZoomReplotDeferScope defer(this);
        const bool handled = QwtPlotZoomer::eventFilter(object, event);
        defer.flush();
        return handled;
    }
    return QwtPlotZoomer::eventFilter(object, event);
}

void XAxisOnlyZoomer::widgetMouseReleaseEvent(QMouseEvent* event) {
    if (m_resetTriggers.testFlag(ResetTrigger::RightClick) && event &&
        event->button() == Qt::RightButton) {
        resetToFullView();
        return;
    }
    QwtPlotZoomer::widgetMouseReleaseEvent(event);
}

bool XAxisOnlyZoomer::accept(QPolygon& pa) const {
    if (pa.count() < 2) return false;

    // Get the rectangle from the polygon
    QRect polyRect = pa.boundingRect();

    // 单击 / 微小拖动过滤：橡皮筋矩形的像素宽度小于阈值时，
    // 视为误触（既包括"鼠标单击未拖动"的零像素情况，也包括只拖了几个像素），
    // 直接拒绝缩放。注意这里只看 X 像素宽度，因为本类只做 X 轴缩放，
    // 用户哪怕画了一个很高但非常窄的矩形，缩出来也是没意义的一小段 X 区间。
    if (m_minSelectionPixels > 0 && polyRect.width() < m_minSelectionPixels) {
        return false;
    }

    QRectF rect = invTransform(polyRect);

    if (plot()) {
        // Preserve Y-axis range - get current plot's Y-axis range
        QwtScaleDiv yDiv = plot()->axisScaleDiv(QwtPlot::yLeft);
        rect.setTop(yDiv.lowerBound());
        rect.setBottom(yDiv.upperBound());

        // Ensure X-axis coordinates are not less than 0 (除非使用方允许横轴为负)
        if (!m_allowNegativeX && rect.left() < 0.0) {
            double width = rect.width();
            rect.setLeft(0.0);
            rect.setRight(width);
        }
        if (!m_allowNegativeX && rect.right() < 0.0) {
            rect.setRight(0.0);
        }

        // 确保X轴范围最小不小于10，并且端点为整数
        double range = rect.right() - rect.left();
        if (range < 10.0) {
            // 如果范围小于10，扩展范围到10
            double center = (rect.left() + rect.right()) / 2.0;
            rect.setLeft(center - 5.0);
            rect.setRight(center + 5.0);
        }

        // 确保端点为整数
        rect.setLeft(floor(rect.left()));
        rect.setRight(ceil(rect.right()));

        // Transform back to polygon
        QRect newPolyRect = transform(rect);
        pa.clear();
        pa << newPolyRect.topLeft() << newPolyRect.bottomRight();
    }

    return QwtPlotZoomer::accept(pa);
}

void XAxisOnlyZoomer::zoom(const QRectF& rect) {
    ZoomReplotDeferScope defer(this);
    QwtPlotZoomer::zoom(rect);
    defer.flush();
}

void XAxisOnlyZoomer::zoom(int offset) {
    ZoomReplotDeferScope defer(this);
    QwtPlotZoomer::zoom(offset);
    defer.flush();
}

// Override end to emit our custom signal
bool XAxisOnlyZoomer::end(bool ok) {
    // 打开了恢复全图时: 在缩放起点上开始新的放大, 先把起点更新成当前视图。起点是构造时记下的,
    // 那时曲线往往还没画, 不更新的话中键后退 / 加减号会退到 Qwt 的默认范围。
    if (m_resetTriggers.toInt() != 0 && ok && zoomRectIndex() == 0) setZoomBase(false);
    ZoomReplotDeferScope defer(this);
    const bool result = QwtPlotZoomer::end(ok);
    if (ok && result) {
        defer.requestXAxisZoomed();
    }
    defer.flush();
    return result;
}

void XAxisOnlyZoomer::rescale() {
    // Re-entrancy from setZoomStack() while syncing Y into the zoom stack.
    if (m_resyncingZoomStackY)
        return;

    QPointer<QwtPlot> plt(plot());
    if (!plt)
        return;
    QPointer<XAxisOnlyZoomer> self(this);

    const QwtScaleDiv xDiv = plt->axisScaleDiv(xAxis());
    const QwtScaleDiv yDiv = plt->axisScaleDiv(yAxis());

    const QRectF rect = zoomRect();
    double x1 = rect.left();
    double x2 = rect.right();
    if (!xDiv.isIncreasing())
        qSwap(x1, x2);

    const bool needReplot = (xDiv.lowerBound() != x1 || xDiv.upperBound() != x2);
    {
        AutoReplotGuard guard(plt);
        // Only touch X. Keep the current Y scale (manual limits / auto-Y) intact.
        if (needReplot) {
            plt->setAxisScale(xAxis(), x1, x2);
            plt->updateAxes();
            if (!self || !plt)
                return;
        }

        // Keep zoomRect()/zoomed(QRectF) Y in sync with the live axis before replot() so a
        // scalesChanged() subscriber destroying this zoomer never leaves stale stack updates after replot().
        QStack<QRectF> stack = zoomStack();
        const int idx = static_cast<int>(zoomRectIndex());
        if (idx >= 0 && idx < stack.size()) {
            QRectF entry = stack.at(idx);
            entry.setLeft(x1);
            entry.setRight(x2);
            entry.setTop(yDiv.lowerBound());
            entry.setBottom(yDiv.upperBound());
            if (entry != zoomRect()) {
                stack[idx] = entry;
                m_resyncingZoomStackY = true;
                setZoomStack(stack, idx);
                if (!self)
                    return;
                m_resyncingZoomStackY = false;
            }
        }
    }

    if (needReplot && plt) {
        if (!ZoomReplotDeferScope::deferReplotIfActive(this, plt)) {
            // Entered via an unwrapped non-virtual QwtPlotZoomer public method (e.g. setZoomStack,
            // setZoomBase(QRectF), moveTo, moveBy): queue replot() so base frames unwind before
            // scalesChanged() runs (LQ-R4-01).
            scheduleDeferredPlotReplot(plt);
        }
    }
}

void XAxisOnlyZoomer::widgetMouseDoubleClickEvent(QMouseEvent* event) {
    // 左键双击 = 一键还原视图。
    // 双击事件序列是 Press → Release → Press → DblClick → Release，
    // 第二次 Press 已经把 picker 推到 active 状态、rubber band 已经开始画了，
    // 所以这里先 reset() 清掉这次还没完成的选择，再发 resetRequested 信号。
    // 不调用基类，避免基类把双击再当成一次额外的 begin()。
    if (event && event->button() == Qt::LeftButton) {
        reset();
        if (m_resetTriggers.testFlag(ResetTrigger::DoubleClick))
            resetToFullView();   // 里面会发 resetRequested
        else
            emit resetRequested();
        return;
    }
    QwtPlotZoomer::widgetMouseDoubleClickEvent(event);
}

///////////////////////////////////////////////////////////////////////////////////////////////////
XAxisOnlyMagnifier::XAxisOnlyMagnifier(QWidget* canvas) : QwtPlotMagnifier(canvas) {
    setWheelFactor(1.1);
}

void XAxisOnlyMagnifier::rescale(double factor) {
    QPointer<QwtPlot> plt(plot());
    if (!plt) return;
    QPointer<XAxisOnlyMagnifier> self(this);

    // Get current scale divisions
    QwtScaleDiv xDiv = plt->axisScaleDiv(QwtPlot::xBottom);
    QwtScaleDiv yDiv = plt->axisScaleDiv(QwtPlot::yLeft);

    // Only rescale X-axis
    double xCenter = (xDiv.upperBound() + xDiv.lowerBound()) / 2.0;
    double xRange = xDiv.upperBound() - xDiv.lowerBound();
    double newXRange = xRange / factor;

    double newXLower = xCenter - newXRange / 2.0;
    double newXUpper = xCenter + newXRange / 2.0;

    // Ensure X-axis coordinates are not less than 0 (除非使用方允许横轴为负)
    if (!m_allowNegativeX && newXLower < 0.0) {
        newXUpper += (0.0 - newXLower);  // Shift the range to the right
        newXLower = 0.0;
    }

    // 确保X轴范围最小不小于10，并且端点为整数
    double range = newXUpper - newXLower;
    if (range < 10.0) {
        // 如果范围小于10，扩展范围到10
        double center = (newXLower + newXUpper) / 2.0;
        newXLower = center - 5.0;
        newXUpper = center + 5.0;
    }

    // 确保端点为整数
    newXLower = floor(newXLower);
    newXUpper = ceil(newXUpper);

    // Set new X-axis range while preserving Y-axis range
    {
        AutoReplotGuard guard(plt);
        plt->setAxisScale(QwtPlot::xBottom, newXLower, newXUpper);
    }
    if (!plt) return;
    plt->replot();
    if (!self) return;

    // Emit synchronization signal
    QRectF newRect(newXLower, yDiv.lowerBound(), newXUpper - newXLower,
                   yDiv.upperBound() - yDiv.lowerBound());
    emit xAxisRescaled(newRect);
}

///////////////////////////////////////////////////////////////////////////////////////////////////

xQwtCurveScaling::xQwtCurveScaling(QwtPlot* plot, QwtAxisId yAxis)
    : QObject(plot), m_plot(plot), m_yAxis(yAxis), m_canvas(plot->canvas()) {
    m_box = new QFrame(m_canvas);
    m_box->setObjectName(QStringLiteral("xQwtCurveScalingBox"));
    // 与 xQwtAttachCanvasLegend 的图例同一套外观
    m_box->setStyleSheet(QStringLiteral(
        "#xQwtCurveScalingBox { background: rgba(255, 255, 255, 215);"
        " border: 1px solid #d5dde7; border-radius: 6px; }"));
    auto* layout = new QHBoxLayout(m_box);
    layout->setContentsMargins(8, 3, 8, 3);
    layout->setSpacing(10);
    // 同一个父控件里的单选框默认互斥
    m_absoluteButton = new QRadioButton(tr("Absolute"), m_box);
    m_perCurveButton = new QRadioButton(tr("Per-curve range"), m_box);
    m_absoluteButton->setChecked(true);
    layout->addWidget(m_absoluteButton);
    layout->addWidget(m_perCurveButton);
    connect(m_perCurveButton, &QRadioButton::toggled, this,
            [this](bool on) { setMode(on ? Mode::PerCurve : Mode::Absolute); });

    connect(plot, &QwtPlot::itemAttached, this, &xQwtCurveScaling::onItemAttached);
    // 横轴缩放 / 平移后, 打开了 setAbsoluteFitVisible 时按可见部分重定纵轴
    connect(plot->axisWidget(QwtAxis::XBottom), &QwtScaleWidget::scaleDivChanged, this, [this]() {
        if (m_fitVisible && m_mode == Mode::Absolute) scheduleFit();
    });
    m_canvas->installEventFilter(this);
    updateOverlay();
}

// 若缩放器先于轴控件销毁，立即撤下并退役纵轴把手（轴先随 plot 销毁时 QPointer m_handles 已置空，不会重复析构）。
xQwtCurveScaling::~xQwtCurveScaling() {
    if (auto* handles = static_cast<xScaleBoundHandles*>(m_handles.data())) {
        m_handles = nullptr;
        handles->retire();
    }
}

void xQwtCurveScaling::setMode(Mode mode) {
    if (mode == m_mode) return;
    QPointer<xQwtCurveScaling> self(this);
    QPointer<QwtPlot> plt(m_plot);
    if (!plt) return;
    m_mode = mode;
    // 切换模式即回到该模式的默认纵轴, 手动拖的范围作废
    const bool was_manual = m_manualY;
    m_manualY = false;
    {
        const QSignalBlocker block_absolute(m_absoluteButton);
        const QSignalBlocker block_per_curve(m_perCurveButton);
        (mode == Mode::PerCurve ? m_perCurveButton : m_absoluteButton)->setChecked(true);
    }
    {
        AutoReplotGuard guard(plt);
        if (mode == Mode::PerCurve) {
            // 记下切换前的纵轴, 切回绝对值时原样恢复 (手动拖的不算, 按自动记)
            m_axisTitle = plt->axisTitle(m_yAxis);
            m_axisAutoScale = was_manual || plt->axisAutoScale(m_yAxis);
            m_axisInterval = plt->axisInterval(m_yAxis);
            for (QwtPlotCurve* curve : curves()) applyToCurve(curve);
        } else {
            for (QwtPlotCurve* curve : curves()) restoreCurve(curve);
        }
        applyAxis();
        updateOverlay();
    }
    if (!self || !plt) return;
    plt->replot();
    if (!self) return;
    emit modeChanged(mode);
}

void xQwtCurveScaling::setModeLabels(const QString& absolute, const QString& perCurve) {
    QPointer<QwtPlot> plt(m_plot);
    bool wasAuto = false;
    {
        AutoReplotGuard guard(plt);
        wasAuto = guard.wasAutoReplot();
        m_absoluteButton->setText(absolute);
        m_perCurveButton->setText(perCurve);
        updateOverlay();
    }
    if (wasAuto && plt) {
        plt->replot();
    }
}

void xQwtCurveScaling::setModeSwitchVisible(bool on) {
    if (on == m_switchVisible) return;
    QPointer<xQwtCurveScaling> self(this);
    QPointer<QwtPlot> plt(m_plot);
    if (!plt) return;
    m_switchVisible = on;
    {
        AutoReplotGuard guard(plt);
        updateOverlay();
    }
    if (!self || !plt) return;
    plt->replot();   // 叠加图例的纵向偏移跟着变
}

void xQwtCurveScaling::setCurveRange(QwtPlotCurve* curve, const xValueRange& range) {
    if (!curve) return;
    if (!range.isValid()) {
        clearCurveRange(curve);
        return;
    }
    m_ranges.insert(curve, range);
    if (m_mode == Mode::PerCurve && curve->plot() == m_plot && curve->yAxis() == m_yAxis) {
        QPointer<xQwtCurveScaling> self(this);
        QPointer<QwtPlot> plt(m_plot);
        bool wasAuto = false;
        {
            AutoReplotGuard guard(plt);
            wasAuto = guard.wasAutoReplot();
            applyToCurve(curve);
        }
        if (wasAuto) {
            if (plt) plt->replot();
        } else if (self) {
            scheduleReplot();
        }
    }
}

void xQwtCurveScaling::clearCurveRange(QwtPlotCurve* curve) {
    if (!curve) return;
    m_ranges.remove(curve);
    if (m_mode == Mode::PerCurve && curve->plot() == m_plot && curve->yAxis() == m_yAxis) {
        QPointer<xQwtCurveScaling> self(this);
        QPointer<QwtPlot> plt(m_plot);
        bool wasAuto = false;
        {
            AutoReplotGuard guard(plt);
            wasAuto = guard.wasAutoReplot();
            applyToCurve(curve);
        }
        if (wasAuto) {
            if (plt) plt->replot();
        } else if (self) {
            scheduleReplot();
        }
    }
}

xValueRange xQwtCurveScaling::curveRange(const QwtPlotCurve* curve) const {
    if (!curve) return {0.0, 1.0};
    const auto it = m_ranges.constFind(curve);
    if (it != m_ranges.constEnd()) return *it;
    const xValueRange range = autoRange(curve);
    return range.isValid() ? range : xValueRange{0.0, 1.0};   // 空曲线也给个有效量程, 换算不除零
}

double xQwtCurveScaling::toValue(const QwtPlotCurve* curve, double percent) const {
    return curveRange(curve).fromPercent(percent);
}

void xQwtCurveScaling::refresh() {
    QPointer<xQwtCurveScaling> self(this);
    QPointer<QwtPlot> plt(m_plot);
    bool wasAuto = false;
    {
        AutoReplotGuard guard(plt);
        wasAuto = guard.wasAutoReplot();
        if (m_mode == Mode::PerCurve) {
            for (QwtPlotCurve* curve : curves()) applyToCurve(curve);
        }
        updateOverlay();
    }
    if (wasAuto) {
        if (plt) plt->replot();
    } else if (self) {
        scheduleReplot();
    }
    if (self) {
        scheduleFit();
    }
}

void xQwtCurveScaling::setAbsoluteFitVisible(bool on) {
    if (on == m_fitVisible) return;
    m_fitVisible = on;
    if (m_mode != Mode::Absolute) {
        // 按量程模式下纵轴固定 0-100, 切回绝对值时再按它办。关掉时把切回用的存档改成自动范围:
        // 存档可能是拟合留下的固定区间, 照它恢复会把窗外的点裁掉
        if (!on) m_axisAutoScale = true;
        return;
    }
    if (on) {
        scheduleFit();
    } else if (!m_manualY) {   // 手动拖的范围留着, 直到 resetYBounds 或切模式
        QPointer<xQwtCurveScaling> self(this);
        QPointer<QwtPlot> plt(m_plot);
        bool wasAuto = false;
        {
            AutoReplotGuard guard(plt);
            wasAuto = guard.wasAutoReplot();
            if (plt) plt->setAxisAutoScale(m_yAxis, true);
        }
        if (wasAuto) {
            if (plt) plt->replot();
        } else if (self) {
            scheduleReplot();
        }
    }
}

bool xQwtCurveScaling::eventFilter(QObject* watched, QEvent* event) {
    // plot 析构时 QwtPlot 的私有数据先删, 画布随后才拆, 拆的时候还会收到 Destroy 等事件:
    // 这里先看事件类型, 也不经 m_plot 取画布, 摆放单选框只碰画布和单选框自己。
    if (event->type() == QEvent::Resize && watched == m_canvas) positionBox();
    return QObject::eventFilter(watched, event);
}

void xQwtCurveScaling::positionBox() {
    const int margin = 8;
    m_box->adjustSize();
    m_box->move(m_canvas->width() - m_box->width() - margin, margin);
    m_box->raise();
}

void xQwtCurveScaling::onItemAttached(QwtPlotItem* item, bool on) {
    // 曲线被删除时是在 QwtPlotItem 的析构函数里摘下的, 那时动态类型已退回 QwtPlotItem,
    // rtti() 不再是 Rtti_PlotCurve: 只清记录, 不碰它 (它的数据连同代理由 QwtPlotCurve 删掉)。
    QPointer<xQwtCurveScaling> self(this);
    QPointer<QwtPlot> plt(m_plot);
    const int rtti = item->rtti();
    if (!on) {
        {
            AutoReplotGuard guard(plt);
            if (rtti == QwtPlotItem::Rtti_PlotCurve) restoreCurve(static_cast<QwtPlotCurve*>(item));
            m_ranges.remove(item);
            m_titles.remove(item);
            m_legendOffsets.remove(item);
            updateOverlay();
        }
        if (self) scheduleFit();   // 少了曲线, 可见部分的范围可能变了
        return;
    }
    bool needReplot = false;
    {
        AutoReplotGuard guard(plt);
        if (rtti == QwtPlotItem::Rtti_PlotCurve && m_mode == Mode::PerCurve && item->yAxis() == m_yAxis) {
            applyToCurve(static_cast<QwtPlotCurve*>(item));
            needReplot = true;
        }
        if (rtti == QwtPlotItem::Rtti_PlotCurve || rtti == QwtPlotItem::Rtti_PlotLegend) updateOverlay();
    }
    if (!self) return;
    if (needReplot) scheduleReplot();
    if (rtti == QwtPlotItem::Rtti_PlotCurve) scheduleFit();
}

QList<QwtPlotCurve*> xQwtCurveScaling::curves() const {
    QList<QwtPlotCurve*> list;
    for (QwtPlotItem* item : m_plot->itemList(QwtPlotItem::Rtti_PlotCurve)) {
        if (item->yAxis() == m_yAxis) list.append(static_cast<QwtPlotCurve*>(item));
    }
    return list;
}

void xQwtCurveScaling::applyToCurve(QwtPlotCurve* curve) {
    const xValueRange range = curveRange(curve);   // 先算: 自动量程要读原数据
    if (auto* scaled = dynamic_cast<xScaledSeriesData*>(curve->data())) {
        scaled->setRange(range);
    } else {
        // swapData 换下原数据而不删除它, 原数据改由代理持有
        curve->swapData(new xScaledSeriesData(curve->data(), range));
    }
    if (!m_titles.contains(curve)) m_titles.insert(curve, curve->title());
    QwtText title = m_titles.value(curve);
    title.setText(QStringLiteral("%1  [%2, %3]").arg(title.text(),
                                                     QString::number(range.lower, 'g', 5),
                                                     QString::number(range.upper, 'g', 5)));
    curve->setTitle(title);
    curve->itemChanged();
}

void xQwtCurveScaling::restoreCurve(QwtPlotCurve* curve) {
    if (auto* scaled = dynamic_cast<xScaledSeriesData*>(curve->data())) {
        curve->swapData(scaled->takeOriginal());
        delete scaled;
        curve->itemChanged();
    }
    const auto it = m_titles.find(curve);
    if (it != m_titles.end()) {
        curve->setTitle(*it);
        m_titles.erase(it);
    }
}

void xQwtCurveScaling::applyAxis() {
    if (m_mode == Mode::PerCurve) {
        QwtText title = m_axisTitle;   // 沿用原标题的字体和颜色
        title.setText(QStringLiteral("%"));
        m_plot->setAxisTitle(m_yAxis, title);
        m_plot->setAxisScale(m_yAxis, 0.0, 100.0);
    } else {
        m_plot->setAxisTitle(m_yAxis, m_axisTitle);
        if (m_fitVisible && applyVisibleFit()) return;   // 按可见部分定; 可见范围里没有点就照原样恢复
        if (m_axisAutoScale)
            m_plot->setAxisAutoScale(m_yAxis, true);
        else
            m_plot->setAxisScale(m_yAxis, m_axisInterval.minValue(), m_axisInterval.maxValue());
    }
}

void xQwtCurveScaling::setYBoundHandles(bool on) {
    if (on == (m_handles != nullptr)) return;
    if (on) {
        struct DragBounds {
            bool valid = false;
            double lower = 0.0;
            double upper = 0.0;
        };
        auto drag = std::make_shared<DragBounds>();
        QPointer<xQwtCurveScaling> self(this);
        xBoundHandlesTarget target;
        target.begin = [drag]() { drag->valid = false; };
        target.set = [self, drag](double lower, double upper) {
            if (!self) return;
            if (!(std::isfinite(lower) && std::isfinite(upper) && upper > lower)) return;
            drag->valid = true;
            drag->lower = lower;
            drag->upper = upper;
            self->setYBounds(lower, upper);
        };
        target.end = [self, drag]() {
            if (!self || !drag->valid || !self->m_manualY) return;
            drag->valid = false;
            emit self->yBoundsEdited(drag->lower, drag->upper);
        };
        target.reset = [self]() {
            if (!self) return;
            self->resetYBounds();
        };
        m_handles = new xScaleBoundHandles(m_plot->axisWidget(m_yAxis), std::move(target));
    } else {
        if (auto* handles = static_cast<xScaleBoundHandles*>(m_handles.data())) {
            m_handles = nullptr;
            handles->retire();
        }
    }
}

void xQwtCurveScaling::setYBounds(double lower, double upper) {
    if (!(std::isfinite(lower) && std::isfinite(upper) && upper > lower)) return;
    QPointer<xQwtCurveScaling> self(this);
    QPointer<QwtPlot> plt(m_plot);
    if (!plt) return;
    m_manualY = true;
    bool wasAuto = false;
    {
        AutoReplotGuard guard(plt);
        wasAuto = guard.wasAutoReplot();
        plt->setAxisScale(m_yAxis, lower, upper);
    }
    if (wasAuto) {
        if (plt) plt->replot();
        return;
    }
    if (!self) return;
    scheduleReplot();
}

void xQwtCurveScaling::resetYBounds() {
    QPointer<xQwtCurveScaling> self(this);
    QPointer<QwtPlot> plt(m_plot);
    if (!plt) return;
    m_manualY = false;
    {
        AutoReplotGuard guard(plt);
        if (m_mode == Mode::PerCurve)
            plt->setAxisScale(m_yAxis, 0.0, 100.0);
        else if (!(m_fitVisible && applyVisibleFit()))
            plt->setAxisAutoScale(m_yAxis, true);
    }
    if (!self || !plt) return;
    plt->replot();
    if (!self) return;
    emit yBoundsReset();
}

bool xQwtCurveScaling::applyVisibleFit() {
    if (!m_fitVisible || m_mode != Mode::Absolute || m_manualY) return false;   // 手动定的不动
    // 横轴当前范围内、显示中的曲线的点; 时间序列量大, 但只是顺序扫一遍取最小 / 最大值
    const QwtInterval visible = m_plot->axisInterval(QwtAxis::XBottom).normalized();
    double lower = std::numeric_limits<double>::infinity();
    double upper = -std::numeric_limits<double>::infinity();
    for (QwtPlotCurve* curve : curves()) {
        if (!curve->isVisible() || curve->xAxis() != QwtAxis::XBottom) continue;
        const QwtSeriesData<QPointF>* data = curve->data();
        const size_t n = data ? data->size() : 0;
        for (size_t i = 0; i < n; ++i) {
            const QPointF p = data->sample(i);
            if (p.x() < visible.minValue() || p.x() > visible.maxValue() || !std::isfinite(p.y())) continue;
            lower = std::min(lower, p.y());
            upper = std::max(upper, p.y());
        }
    }
    if (!(lower <= upper)) return false;
    // 照 Qwt 自动范围的做法交给纵轴的刻度引擎取整, 刻度和边界都是整齐的数
    double step = 0.0;
    m_plot->axisScaleEngine(m_yAxis)->autoScale(m_plot->axisMaxMajor(m_yAxis), lower, upper, step);
    m_plot->setAxisScale(m_yAxis, lower, upper, step);
    return true;
}

void xQwtCurveScaling::scheduleFit() {
    if (!m_fitVisible || m_mode != Mode::Absolute || m_manualY || m_fitPending) return;
    // 排到下一轮: 横轴的 scaleDivChanged 是在 replot 当中发的, 不能在里面再 replot
    m_fitPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_fitPending = false;
        QPointer<QwtPlot> plt(m_plot);
        if (!plt) return;
        bool applied = false;
        {
            AutoReplotGuard guard(plt);
            applied = applyVisibleFit();
        }
        if (applied && plt) plt->replot();
    });
}

void xQwtCurveScaling::updateOverlay() {
    // 单条曲线按自己的量程看也有用, 有曲线 (列在图例里的) 就显示; 一条都没有时隐藏,
    // 按量程模式下一直显示, 好切回去; 使用方关掉了就一直不显示
    int listed = 0;
    for (QwtPlotCurve* curve : curves())
        if (curve->testItemAttribute(QwtPlotItem::Legend)) ++listed;
    const bool visible = m_switchVisible && (m_mode == Mode::PerCurve || listed >= 1);
    m_box->setVisible(visible);
    positionBox();

    // 右上角的叠加图例让到单选框下面
    for (QwtPlotItem* item : m_plot->itemList(QwtPlotItem::Rtti_PlotLegend)) {
        auto* legend = static_cast<QwtPlotLegendItem*>(item);
        const Qt::Alignment alignment = legend->alignmentInCanvas();
        if (!(alignment & Qt::AlignTop) || !(alignment & Qt::AlignRight)) continue;
        if (!m_legendOffsets.contains(item))
            m_legendOffsets.insert(item, legend->offsetInCanvas(Qt::Vertical));
        const int base = m_legendOffsets.value(item);
        legend->setOffsetInCanvas(Qt::Vertical, visible ? base + m_box->height() + 6 : base);
    }
}

void xQwtCurveScaling::scheduleReplot() {
    if (m_replotPending) return;
    m_replotPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_replotPending = false;
        if (m_plot) m_plot->replot();
    });
}
