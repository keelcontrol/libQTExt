// ***************************************************************
//  GTest coverage: xQwtCurveScaling yBoundsEdited / yBoundsReset signals
// ***************************************************************
#include "xQwtChart.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QCursor>
#include <QKeyEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QStack>
#include <qwt_plot_curve.h>
#include <qwt_scale_draw.h>
#include <qwt_scale_map.h>
#include <qwt_scale_widget.h>

#include <cmath>

namespace {

void ensureApplication() {
    if (QApplication::instance() != nullptr) {
        return;
    }
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    static int argc = 1;
    static char arg0[] = "test_qwt_curve_scaling";
    static char* argv[] = {arg0, nullptr};
    static QApplication app(argc, argv);
}

class QwtCurveScalingTest : public ::testing::Test {
  protected:
    void SetUp() override { ensureApplication(); }
};

QWidget* findHandleWidget(QwtPlot* plot, QwtAxisId axis) {
    QwtScaleWidget* scaleWidget = plot->axisWidget(axis);
    if (!scaleWidget) return nullptr;
    const auto children = scaleWidget->findChildren<QWidget*>();
    return children.isEmpty() ? nullptr : children.first();
}

void attachLineCurve(QwtPlot* plot, QwtAxisId yAxis, double y0, double y1) {
    auto* curve = new QwtPlotCurve(QStringLiteral("C"));
    curve->setYAxis(yAxis);
    QPolygonF pts;
    pts << QPointF(0.0, y0) << QPointF(100.0, y1);
    curve->setSamples(pts);
    curve->attach(plot);
}

void sendDrag(QWidget* target, const QPointF& pressPt, const QPointF& movePt,
              const QPointF& releasePt) {
    QMouseEvent press(QEvent::MouseButtonPress, pressPt, target->mapToGlobal(pressPt),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, movePt, target->mapToGlobal(movePt),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, releasePt, target->mapToGlobal(releasePt),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &move);
    QApplication::sendEvent(target, &release);
}

}  // namespace

TEST_F(QwtCurveScalingTest, ExposesYBoundsEditedAndResetSignals) {
    const QMetaObject& mo = xQwtCurveScaling::staticMetaObject;
    EXPECT_GE(mo.indexOfSignal("yBoundsEdited(double,double)"), 0);
    EXPECT_GE(mo.indexOfSignal("yBoundsReset()"), 0);
    EXPECT_GE(mo.indexOfSignal("modeChanged(xQwtCurveScaling::Mode)"), 0);
}

TEST_F(QwtCurveScalingTest, DraggingUpperAndLowerHandlesEmitsExactEditedBoundsOnceOnRelease) {
    for (bool autoReplot : {false, true}) {
        xQwtPlot plot;
        plot.setAutoReplot(autoReplot);
        plot.resize(640, 320);
        plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
        plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
        attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

        xQwtCurveScaling scaling(&plot, QwtAxis::YLeft);
        scaling.setModeSwitchVisible(false);
        scaling.setYBoundHandles(true);
        plot.show();
        plot.replot();
        QApplication::processEvents();

        QWidget* handles = findHandleWidget(&plot, QwtAxis::YLeft);
        ASSERT_NE(handles, nullptr);

        QSignalSpy editedSpy(&scaling, &xQwtCurveScaling::yBoundsEdited);
        QSignalSpy resetSpy(&scaling, &xQwtCurveScaling::yBoundsReset);

        // 1. Drag upper handle downward by 40 px: emits once on release (not during move).
        const QwtScaleWidget* leftAxis = plot.axisWidget(QwtAxis::YLeft);
        const QwtInterval beforeIv = plot.axisInterval(QwtAxis::YLeft).normalized();
        const double upperY = leftAxis->scaleDraw()->scaleMap().transform(beforeIv.maxValue());
        const QPointF pStart(handles->width() * 0.5, upperY);
        const QPointF pMid(handles->width() * 0.5, upperY + 20.0);
        const QPointF pEnd(handles->width() * 0.5, upperY + 40.0);

        QMouseEvent press(QEvent::MouseButtonPress, pStart, handles->mapToGlobal(pStart),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, pMid, handles->mapToGlobal(pMid),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(handles, &press);
        QApplication::sendEvent(handles, &move);
        EXPECT_EQ(editedSpy.count(), 0) << "yBoundsEdited must not emit before mouse release";

        QMouseEvent release(QEvent::MouseButtonRelease, pEnd, handles->mapToGlobal(pEnd),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(handles, &release);
        ASSERT_EQ(editedSpy.count(), 1);
        EXPECT_EQ(resetSpy.count(), 0);
        EXPECT_TRUE(scaling.yBoundsManual());

        const double emittedLower = editedSpy.at(0).at(0).toDouble();
        const double emittedUpper = editedSpy.at(0).at(1).toDouble();
        QApplication::processEvents();
        const QwtInterval settledIv = plot.axisInterval(QwtAxis::YLeft).normalized();
        EXPECT_NEAR(emittedLower, settledIv.minValue(), 1e-6);
        EXPECT_NEAR(emittedUpper, settledIv.maxValue(), 1e-6);
        EXPECT_NEAR(emittedLower, beforeIv.minValue(), 1e-6);
        EXPECT_LT(emittedUpper, beforeIv.maxValue() - 1.0);

        // 2. Drag lower handle upward by 30 px.
        editedSpy.clear();
        const double lowerY = leftAxis->scaleDraw()->scaleMap().transform(settledIv.minValue());
        const QPointF lStart(handles->width() * 0.5, lowerY);
        const QPointF lEnd(handles->width() * 0.5, lowerY - 30.0);
        sendDrag(handles, lStart, lEnd, lEnd);
        ASSERT_EQ(editedSpy.count(), 1);
        QApplication::processEvents();
        const QwtInterval settledIv2 = plot.axisInterval(QwtAxis::YLeft).normalized();
        EXPECT_NEAR(editedSpy.at(0).at(0).toDouble(), settledIv2.minValue(), 1e-6);
        EXPECT_NEAR(editedSpy.at(0).at(1).toDouble(), settledIv2.maxValue(), 1e-6);
        EXPECT_GT(settledIv2.minValue(), settledIv.minValue() + 1.0);
    }
}

TEST_F(QwtCurveScalingTest, ClickWithoutDragAndProgrammaticSetDoNotEmitEdited) {
    xQwtPlot plot;
    plot.setAutoReplot(false);
    plot.resize(640, 320);
    plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
    plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
    attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

    xQwtCurveScaling scaling(&plot, QwtAxis::YLeft);
    scaling.setModeSwitchVisible(false);
    scaling.setYBoundHandles(true);
    plot.show();
    plot.replot();
    QApplication::processEvents();

    QWidget* handles = findHandleWidget(&plot, QwtAxis::YLeft);
    ASSERT_NE(handles, nullptr);

    QSignalSpy editedSpy(&scaling, &xQwtCurveScaling::yBoundsEdited);
    QSignalSpy resetSpy(&scaling, &xQwtCurveScaling::yBoundsReset);

    // Click with sub-threshold (< 2 px) move does not edit bounds.
    const QwtScaleWidget* leftAxis = plot.axisWidget(QwtAxis::YLeft);
    const double upperY = leftAxis->scaleDraw()->scaleMap().transform(100.0);
    const QPointF p0(handles->width() * 0.5, upperY);
    const QPointF pTiny(handles->width() * 0.5, upperY + 1.0);
    sendDrag(handles, p0, pTiny, pTiny);
    QApplication::processEvents();
    EXPECT_EQ(editedSpy.count(), 0);
    EXPECT_FALSE(scaling.yBoundsManual());

    // Programmatic setYBounds does not emit yBoundsEdited (prevents feedback loop on mode restore).
    scaling.setYBounds(20.0, 80.0);
    QApplication::processEvents();
    EXPECT_TRUE(scaling.yBoundsManual());
    EXPECT_EQ(editedSpy.count(), 0);
    EXPECT_EQ(resetSpy.count(), 0);

    // Mode toggling does not emit yBoundsEdited or yBoundsReset.
    scaling.setMode(xQwtCurveScaling::Mode::PerCurve);
    scaling.setMode(xQwtCurveScaling::Mode::Absolute);
    QApplication::processEvents();
    EXPECT_EQ(editedSpy.count(), 0);
    EXPECT_EQ(resetSpy.count(), 0);
}

TEST_F(QwtCurveScalingTest, DoubleClickAndResetYBoundsEmitResetAndRightAxisHandleWorks) {
    xQwtPlot plot;
    plot.setAutoReplot(false);
    plot.resize(640, 320);
    plot.setAxisVisible(QwtAxis::YRight, true);
    plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
    plot.setAxisScale(QwtAxis::YRight, 0.0, 200.0);
    attachLineCurve(&plot, QwtAxis::YRight, 20.0, 180.0);

    xQwtCurveScaling rightScaling(&plot, QwtAxis::YRight);
    rightScaling.setModeSwitchVisible(false);
    rightScaling.setYBoundHandles(true);
    plot.show();
    plot.replot();
    QApplication::processEvents();

    QWidget* handles = findHandleWidget(&plot, QwtAxis::YRight);
    ASSERT_NE(handles, nullptr);

    QSignalSpy editedSpy(&rightScaling, &xQwtCurveScaling::yBoundsEdited);
    QSignalSpy resetSpy(&rightScaling, &xQwtCurveScaling::yBoundsReset);

    // Drag right-axis upper handle.
    const QwtScaleWidget* rightAxis = plot.axisWidget(QwtAxis::YRight);
    const double upperY = rightAxis->scaleDraw()->scaleMap().transform(200.0);
    const QPointF p0(handles->width() * 0.5, upperY);
    const QPointF p1(handles->width() * 0.5, upperY + 35.0);
    sendDrag(handles, p0, p1, p1);
    ASSERT_EQ(editedSpy.count(), 1);
    EXPECT_TRUE(rightScaling.yBoundsManual());
    QApplication::processEvents();

    // Double-click axis handle -> resets Y bounds & emits yBoundsReset() once.
    QMouseEvent dbl(QEvent::MouseButtonDblClick, p0, handles->mapToGlobal(p0),
                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(handles, &dbl);
    QApplication::processEvents();
    EXPECT_FALSE(rightScaling.yBoundsManual());
    EXPECT_EQ(resetSpy.count(), 1);

    // Programmatic resetYBounds() also emits yBoundsReset().
    rightScaling.setYBounds(10.0, 190.0);
    EXPECT_TRUE(rightScaling.yBoundsManual());
    rightScaling.resetYBounds();
    EXPECT_FALSE(rightScaling.yBoundsManual());
    EXPECT_EQ(resetSpy.count(), 2);

    // If resetYBounds() occurs mid-drag before release, release must NOT emit stale yBoundsEdited.
    editedSpy.clear();
    const double upperY2 =
        rightAxis->scaleDraw()->scaleMap().transform(plot.axisInterval(QwtAxis::YRight).maxValue());
    const QPointF m0(handles->width() * 0.5, upperY2);
    const QPointF m1(handles->width() * 0.5, upperY2 + 30.0);
    QMouseEvent press(QEvent::MouseButtonPress, m0, handles->mapToGlobal(m0),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, m1, handles->mapToGlobal(m1),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(handles, &press);
    QApplication::sendEvent(handles, &move);
    rightScaling.resetYBounds();
    QMouseEvent release(QEvent::MouseButtonRelease, m0, handles->mapToGlobal(m0),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(handles, &release);
    EXPECT_EQ(editedSpy.count(), 0);
}

TEST_F(QwtCurveScalingTest, DestroyingScalerInsideYBoundsEditedRetiresHandleSafely) {
    xQwtPlot plot;
    plot.setAutoReplot(false);
    plot.resize(640, 320);
    plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
    plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
    attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

    QPointer<xQwtCurveScaling> scaling = new xQwtCurveScaling(&plot, QwtAxis::YLeft);
    scaling->setModeSwitchVisible(false);
    scaling->setYBoundHandles(true);
    plot.show();
    plot.replot();
    QApplication::processEvents();

    QPointer<QWidget> handles = findHandleWidget(&plot, QwtAxis::YLeft);
    ASSERT_NE(handles.data(), nullptr);

    int editedCount = 0;
    QObject::connect(scaling, &xQwtCurveScaling::yBoundsEdited, &plot,
                     [&](double, double) {
                         ++editedCount;
                         delete scaling.data();
                     });

    const QwtScaleWidget* leftAxis = plot.axisWidget(QwtAxis::YLeft);
    const double upperY = leftAxis->scaleDraw()->scaleMap().transform(100.0);
    const QPointF p0(handles->width() * 0.5, upperY);
    const QPointF p1(handles->width() * 0.5, upperY + 35.0);
    sendDrag(handles, p0, p1, p1);

    EXPECT_EQ(editedCount, 1);
    EXPECT_TRUE(scaling.isNull());
    // Handle must be retired & detached from the axis widget immediately (not left visible on axis).
    EXPECT_EQ(findHandleWidget(&plot, QwtAxis::YLeft), nullptr);

    // Subsequent resize/mouse events on the surviving plot/axis must not touch destroyed scaler.
    plot.resize(700, 360);
    QApplication::processEvents();
    EXPECT_TRUE(handles.isNull());
    EXPECT_EQ(findHandleWidget(&plot, QwtAxis::YLeft), nullptr);
}

TEST_F(QwtCurveScalingTest, DestroyingScalerInsideScalesChangedDuringResetSkipsYBoundsReset) {
    for (bool viaDoubleClick : {true, false}) {
        xQwtPlot plot;
        plot.setAutoReplot(false);
        plot.resize(640, 320);
        plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
        plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
        attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

        QPointer<xQwtCurveScaling> scaling = new xQwtCurveScaling(&plot, QwtAxis::YLeft);
        scaling->setModeSwitchVisible(false);
        scaling->setYBoundHandles(true);
        plot.show();
        plot.replot();
        QApplication::processEvents();

        scaling->setYBounds(20.0, 80.0);
        QApplication::processEvents();

        QPointer<QWidget> handles = findHandleWidget(&plot, QwtAxis::YLeft);
        ASSERT_NE(handles.data(), nullptr);

        int resetCount = 0;
        QObject::connect(scaling, &xQwtCurveScaling::yBoundsReset, &plot, [&]() { ++resetCount; });
        bool armed = true;
        QObject::connect(&plot, &xQwtPlot::scalesChanged, &plot, [&]() {
            if (armed && scaling) {
                armed = false;
                delete scaling.data();
            }
        });

        if (viaDoubleClick) {
            const QwtScaleWidget* leftAxis = plot.axisWidget(QwtAxis::YLeft);
            const double upperY = leftAxis->scaleDraw()->scaleMap().transform(80.0);
            const QPointF pt(handles->width() * 0.5, upperY);
            QMouseEvent dbl(QEvent::MouseButtonDblClick, pt, handles->mapToGlobal(pt),
                            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(handles, &dbl);
        } else {
            scaling->resetYBounds();
        }

        EXPECT_TRUE(scaling.isNull());
        EXPECT_EQ(resetCount, 0) << "yBoundsReset must NOT emit after scaler was destroyed in scalesChanged";
        EXPECT_EQ(findHandleWidget(&plot, QwtAxis::YLeft), nullptr);
        QApplication::processEvents();
        EXPECT_TRUE(handles.isNull());
    }
}

TEST_F(QwtCurveScalingTest, DestroyingScalerDirectlyBeforePlotRetiresHandlesWithoutDoubleFree) {
    xQwtPlot plot;
    plot.setAutoReplot(false);
    plot.resize(640, 320);
    plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
    plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
    attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

    auto* scaling = new xQwtCurveScaling(&plot, QwtAxis::YLeft);
    scaling->setModeSwitchVisible(false);
    scaling->setYBoundHandles(true);
    plot.show();
    plot.replot();
    QApplication::processEvents();

    QPointer<QWidget> handles = findHandleWidget(&plot, QwtAxis::YLeft);
    ASSERT_NE(handles.data(), nullptr);

    delete scaling;
    EXPECT_TRUE(handles.isNull());
    EXPECT_EQ(findHandleWidget(&plot, QwtAxis::YLeft), nullptr);

    plot.resize(720, 360);
    plot.replot();
    QApplication::processEvents();
}

TEST_F(QwtCurveScalingTest, AutoReplotDestroyingScalerInsideScalesChangedIsSafe) {
    // Round 2 LQ-01: With autoReplot == true, destroying xQwtCurveScaling synchronously inside
    // xQwtPlot::scalesChanged during setMode(), setYBounds(), or resetYBounds() must never crash,
    // never perform a second replot, and never emit stale signals.
    enum class EntryPoint { SetModePerCurve, SetYBounds, ResetYBounds };
    for (EntryPoint ep : {EntryPoint::SetModePerCurve, EntryPoint::SetYBounds, EntryPoint::ResetYBounds}) {
        xQwtPlot plot;
        plot.setAutoReplot(false);
        plot.resize(640, 320);
        plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
        plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
        attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

        QPointer<xQwtCurveScaling> scaling = new xQwtCurveScaling(&plot, QwtAxis::YLeft);
        scaling->setModeSwitchVisible(false);
        scaling->setYBoundHandles(true);
        plot.show();
        plot.replot();
        QApplication::processEvents();

        if (ep == EntryPoint::ResetYBounds) {
            scaling->setYBounds(20.0, 80.0);
            QApplication::processEvents();
        }

        QPointer<QWidget> handles = findHandleWidget(&plot, QwtAxis::YLeft);
        ASSERT_NE(handles.data(), nullptr);

        // Enable autoReplot right before invoking the entry point.
        plot.setAutoReplot(true);

        int scalesCount = 0;
        int modeCount = 0;
        int resetCount = 0;
        QObject::connect(scaling, &xQwtCurveScaling::modeChanged, &plot,
                         [&](xQwtCurveScaling::Mode) { ++modeCount; });
        QObject::connect(scaling, &xQwtCurveScaling::yBoundsReset, &plot, [&]() { ++resetCount; });
        QObject::connect(&plot, &xQwtPlot::scalesChanged, &plot, [&]() {
            ++scalesCount;
            if (scaling) {
                delete scaling.data();
            }
        });

        switch (ep) {
            case EntryPoint::SetModePerCurve:
                scaling->setMode(xQwtCurveScaling::Mode::PerCurve);
                break;
            case EntryPoint::SetYBounds:
                scaling->setYBounds(15.0, 85.0);
                break;
            case EntryPoint::ResetYBounds:
                scaling->resetYBounds();
                break;
        }
        QApplication::processEvents();

        EXPECT_TRUE(scaling.isNull());
        EXPECT_EQ(scalesCount, 1) << "Must replot exactly once with no redundant second replot";
        EXPECT_EQ(modeCount, 0);
        EXPECT_EQ(resetCount, 0);
        EXPECT_TRUE(plot.autoReplot()) << "AutoReplotGuard must restore autoReplot state";
        EXPECT_EQ(findHandleWidget(&plot, QwtAxis::YLeft), nullptr);
        EXPECT_TRUE(handles.isNull());
    }
}

TEST_F(QwtCurveScalingTest, DestroyingXAxisZoomerInsideScalesChangedDuringResetToFullViewIsSafe) {
    // Round 2 LQ-01: Destroying XAxisOnlyZoomer synchronously inside xQwtPlot::scalesChanged
    // during resetToFullView() (programmatic & double-click on X handle, with autoReplot off/on)
    // must never touch freed QwtPlotZoomer m_data->zoomStack or leave dangling X handles.
    for (bool autoReplot : {false, true}) {
        for (bool viaDoubleClick : {false, true}) {
            xQwtPlot plot;
            plot.setAutoReplot(false);
            plot.resize(640, 320);
            plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
            plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
            attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

            QPointer<XAxisOnlyZoomer> zoomer = new XAxisOnlyZoomer(plot.canvas());
            zoomer->setXBoundHandles(true);
            plot.show();
            plot.replot();
            QApplication::processEvents();

            // Zoom into a sub-range [20, 60] first so resetToFullView() actually changes X scale.
            plot.setAxisScale(QwtAxis::XBottom, 20.0, 60.0);
            plot.replot();
            QApplication::processEvents();

            QPointer<QWidget> xHandles = findHandleWidget(&plot, QwtAxis::XBottom);
            ASSERT_NE(xHandles.data(), nullptr);

            plot.setAutoReplot(autoReplot);

            int scalesCount = 0;
            int resetReqCount = 0;
            QObject::connect(zoomer, &XAxisOnlyZoomer::resetRequested, &plot,
                             [&]() { ++resetReqCount; });
            QObject::connect(&plot, &xQwtPlot::scalesChanged, &plot, [&]() {
                ++scalesCount;
                if (zoomer) {
                    delete zoomer.data();
                }
            });

            if (viaDoubleClick) {
                const QPointF pt(xHandles->width() * 0.5, xHandles->height() * 0.5);
                QMouseEvent dbl(QEvent::MouseButtonDblClick, pt, xHandles->mapToGlobal(pt),
                                Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(xHandles, &dbl);
            } else {
                zoomer->resetToFullView();
            }
            QApplication::processEvents();

            EXPECT_TRUE(zoomer.isNull());
            EXPECT_EQ(scalesCount, 1);
            EXPECT_EQ(resetReqCount, 0);
            EXPECT_EQ(plot.autoReplot(), autoReplot);
            EXPECT_EQ(findHandleWidget(&plot, QwtAxis::XBottom), nullptr);
            EXPECT_TRUE(xHandles.isNull());
            const QwtInterval restoredX = plot.axisInterval(QwtAxis::XBottom).normalized();
            EXPECT_LE(restoredX.minValue(), 0.0 + 1e-6);
            EXPECT_GE(restoredX.maxValue(), 100.0 - 1e-6);
        }
    }
}

TEST_F(QwtCurveScalingTest, DestroyingXAxisZoomerInsideScalesChangedDuringRubberBandAndRectZoomIsSafe) {
    // Round 3 LQ-R3-01 (Path A): Real rubber-band drag (end() -> zoom(rect)) and programmatic
    // zoom(QRectF) must unwind base QwtPlotZoomer::zoom() BEFORE emitting scalesChanged() so
    // synchronously deleting XAxisOnlyZoomer inside scalesChanged() never UAFs Qwt base.
    for (bool autoReplot : {false, true}) {
        for (bool viaCanvasDrag : {true, false}) {
            xQwtPlot plot;
            plot.setAutoReplot(false);
            plot.resize(640, 320);
            plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
            plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
            attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

            QPointer<XAxisOnlyZoomer> zoomer = new XAxisOnlyZoomer(plot.canvas());
            zoomer->setXBoundHandles(true);
            plot.show();
            plot.replot();
            zoomer->setZoomBase(false);
            QApplication::processEvents();

            QPointer<QWidget> xHandles = findHandleWidget(&plot, QwtAxis::XBottom);
            ASSERT_NE(xHandles.data(), nullptr);

            plot.setAutoReplot(autoReplot);

            int scalesCount = 0;
            int xAxisZoomedCount = 0;
            QObject::connect(zoomer, &XAxisOnlyZoomer::xAxisZoomed, &plot,
                             [&](const QRectF&) { ++xAxisZoomedCount; });
            QObject::connect(&plot, &xQwtPlot::scalesChanged, &plot, [&]() {
                ++scalesCount;
                if (zoomer) {
                    delete zoomer.data();
                }
            });

            if (viaCanvasDrag) {
                QWidget* canvas = plot.canvas();
                const QPointF p0(canvas->width() * 0.20, canvas->height() * 0.50);
                const QPointF p1(canvas->width() * 0.65, canvas->height() * 0.50);
                sendDrag(canvas, p0, p1, p1);
            } else {
                zoomer->zoom(QRectF(20.0, 0.0, 40.0, 100.0));
            }
            QApplication::processEvents();

            EXPECT_TRUE(zoomer.isNull());
            EXPECT_EQ(scalesCount, 1);
            EXPECT_EQ(xAxisZoomedCount, 0);
            EXPECT_EQ(plot.autoReplot(), autoReplot);
            EXPECT_EQ(findHandleWidget(&plot, QwtAxis::XBottom), nullptr);
            EXPECT_TRUE(xHandles.isNull());
            const QwtInterval zoomedX = plot.axisInterval(QwtAxis::XBottom).normalized();
            if (viaCanvasDrag) {
                EXPECT_GT(zoomedX.minValue(), 5.0);
                EXPECT_LT(zoomedX.maxValue(), 85.0);
            } else {
                EXPECT_NEAR(zoomedX.minValue(), 20.0, 1e-6);
                EXPECT_NEAR(zoomedX.maxValue(), 60.0, 1e-6);
            }
        }
    }
}

TEST_F(QwtCurveScalingTest, DestroyingXAxisZoomerInsideScalesChangedDuringStackNavigationIsSafe) {
    // Round 3 LQ-R3-01 (Path B): Stack navigation via zoom(-1), zoom(+1), and real Key_Minus
    // (QwtPlotZoomer::widgetKeyPressEvent) must unwind Qwt base BEFORE scalesChanged() fires.
    enum class NavOp { ZoomBack, ZoomForward, KeyUndo };
    for (bool autoReplot : {false, true}) {
        for (NavOp op : {NavOp::ZoomBack, NavOp::ZoomForward, NavOp::KeyUndo}) {
            xQwtPlot plot;
            plot.setAutoReplot(false);
            plot.resize(640, 320);
            plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
            plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
            attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

            QPointer<XAxisOnlyZoomer> zoomer = new XAxisOnlyZoomer(plot.canvas());
            zoomer->setXBoundHandles(true);
            plot.show();
            plot.replot();
            zoomer->setZoomBase(false);
            QApplication::processEvents();

            // Push two levels onto the zoom stack: [0,100] -> [20,80] -> [30,50].
            zoomer->zoom(QRectF(20.0, 0.0, 60.0, 100.0));
            zoomer->zoom(QRectF(30.0, 0.0, 20.0, 100.0));
            if (op == NavOp::ZoomForward) {
                zoomer->zoom(-1);  // Step back to [20, 80] so zoom(+1) moves forward to [30, 50].
            }
            QApplication::processEvents();

            QPointer<QWidget> xHandles = findHandleWidget(&plot, QwtAxis::XBottom);
            ASSERT_NE(xHandles.data(), nullptr);

            plot.setAutoReplot(autoReplot);

            int scalesCount = 0;
            QObject::connect(&plot, &xQwtPlot::scalesChanged, &plot, [&]() {
                ++scalesCount;
                if (zoomer) {
                    delete zoomer.data();
                }
            });

            if (op == NavOp::ZoomBack) {
                zoomer->zoom(-1);
            } else if (op == NavOp::ZoomForward) {
                zoomer->zoom(+1);
            } else {
                QKeyEvent keyEv(QEvent::KeyPress, Qt::Key_Minus, Qt::NoModifier);
                QApplication::sendEvent(plot.canvas(), &keyEv);
            }
            QApplication::processEvents();

            EXPECT_TRUE(zoomer.isNull());
            EXPECT_EQ(scalesCount, 1);
            EXPECT_EQ(plot.autoReplot(), autoReplot);
            EXPECT_EQ(findHandleWidget(&plot, QwtAxis::XBottom), nullptr);
            EXPECT_TRUE(xHandles.isNull());

            const QwtInterval navX = plot.axisInterval(QwtAxis::XBottom).normalized();
            if (op == NavOp::ZoomForward) {
                EXPECT_NEAR(navX.minValue(), 30.0, 1e-6);
                EXPECT_NEAR(navX.maxValue(), 50.0, 1e-6);
            } else {
                EXPECT_NEAR(navX.minValue(), 20.0, 1e-6);
                EXPECT_NEAR(navX.maxValue(), 80.0, 1e-6);
            }
        }
    }
}

TEST_F(QwtCurveScalingTest, DestroyingXAxisZoomerViaPublicSetZoomStackAndMoveByIsSafe) {
    // Round 4 LQ-R4-01: Unwrapped public non-virtual QwtPlotZoomer methods (setZoomStack on
    // derived or base pointer, moveBy, and setZoomBase(QRectF)) must never replot synchronously
    // inside rescale() while Qwt base frames still access m_data after rescale() returns.
    enum class PublicEntry { DerivedSetZoomStack, BaseSetZoomStack, MoveBy, SetZoomBaseRect };
    for (bool autoReplot : {false, true}) {
        for (PublicEntry entry : {PublicEntry::DerivedSetZoomStack, PublicEntry::BaseSetZoomStack,
                                  PublicEntry::MoveBy, PublicEntry::SetZoomBaseRect}) {
            xQwtPlot plot;
            plot.setAutoReplot(false);
            plot.resize(640, 320);
            plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
            plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
            attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

            QPointer<XAxisOnlyZoomer> zoomer = new XAxisOnlyZoomer(plot.canvas());
            zoomer->setXBoundHandles(true);
            plot.show();
            plot.replot();
            zoomer->setZoomBase(false);
            if (entry == PublicEntry::MoveBy) {
                zoomer->zoom(QRectF(20.0, 0.0, 30.0, 100.0));
            }
            QApplication::processEvents();

            QPointer<QWidget> xHandles = findHandleWidget(&plot, QwtAxis::XBottom);
            ASSERT_NE(xHandles.data(), nullptr);

            plot.setAutoReplot(autoReplot);

            int scalesCount = 0;
            QObject::connect(&plot, &xQwtPlot::scalesChanged, &plot, [&]() {
                ++scalesCount;
                if (zoomer) {
                    delete zoomer.data();
                }
            });

            if (entry == PublicEntry::DerivedSetZoomStack || entry == PublicEntry::BaseSetZoomStack) {
                QStack<QRectF> stack;
                stack.push(QRectF(0.0, 0.0, 100.0, 100.0));
                stack.push(QRectF(25.0, 0.0, 45.0, 100.0));
                if (entry == PublicEntry::DerivedSetZoomStack) {
                    zoomer->setZoomStack(stack, 1);
                } else {
                    static_cast<QwtPlotZoomer*>(zoomer.data())->setZoomStack(stack, 1);
                }
                // Axes are updated synchronously even though replot() is deferred past base unwind.
                EXPECT_NEAR(plot.axisInterval(QwtAxis::XBottom).minValue(), 25.0, 1e-6);
                EXPECT_NEAR(plot.axisInterval(QwtAxis::XBottom).maxValue(), 70.0, 1e-6);
            } else if (entry == PublicEntry::MoveBy) {
                zoomer->moveBy(15.0, 0.0);
                EXPECT_NEAR(plot.axisInterval(QwtAxis::XBottom).minValue(), 35.0, 1e-6);
                EXPECT_NEAR(plot.axisInterval(QwtAxis::XBottom).maxValue(), 65.0, 1e-6);
            } else {
                // Force current axis scale to differ from base so setZoomBase(QRectF) triggers rescale().
                plot.setAutoReplot(false);
                plot.setAxisScale(QwtAxis::XBottom, 10.0, 50.0);
                plot.updateAxes();
                plot.setAutoReplot(autoReplot);
                // Re-anchor with a distinct base rect: scaleRect() != zoomRect() -> rescale().
                zoomer->setZoomBase(QRectF(0.0, 0.0, 100.0, 100.0));
            }

            // Drive the queued replot -> triggers scalesChanged() and deletes zoomer safely!
            QApplication::processEvents();

            if (entry != PublicEntry::SetZoomBaseRect) {
                EXPECT_TRUE(zoomer.isNull());
                EXPECT_EQ(scalesCount, 1);
                EXPECT_EQ(findHandleWidget(&plot, QwtAxis::XBottom), nullptr);
                EXPECT_TRUE(xHandles.isNull());
            } else {
                // Whether or not setZoomBase(QRectF) needed a replot, no crash and clean state!
                EXPECT_LE(scalesCount, 1);
                if (zoomer) {
                    delete zoomer.data();
                    QApplication::processEvents();
                }
            }
            EXPECT_EQ(plot.autoReplot(), autoReplot);
        }
    }
}

TEST_F(QwtCurveScalingTest, KeyboardSelectionOrdersScalesChangedBeforeXAxisZoomedAndSkipsWhenDestroyed) {
    // Round 4 LQ-R4-02: Completing a rubber-band selection via Key_Return runs end() inside
    // eventFilter(KeyPress)'s outer ZoomReplotDeferScope. The outermost flush must:
    //  (a) Surviving zoomer: emit scalesChanged BEFORE xAxisZoomed, each strictly once;
    //  (b) Destroying zoomer inside scalesChanged: emit scalesChanged once and SKIP xAxisZoomed!
    for (bool destroyInScalesChanged : {false, true}) {
        xQwtPlot plot;
        plot.setAutoReplot(false);
        plot.resize(640, 320);
        plot.setAxisScale(QwtAxis::XBottom, 0.0, 100.0);
        plot.setAxisScale(QwtAxis::YLeft, 0.0, 100.0);
        attachLineCurve(&plot, QwtAxis::YLeft, 10.0, 90.0);

        QPointer<XAxisOnlyZoomer> zoomer = new XAxisOnlyZoomer(plot.canvas());
        zoomer->setXBoundHandles(true);
        plot.show();
        plot.replot();
        zoomer->setZoomBase(false);
        QApplication::processEvents();

        QPointer<QWidget> xHandles = findHandleWidget(&plot, QwtAxis::XBottom);
        ASSERT_NE(xHandles.data(), nullptr);

        QStringList order;
        int scalesCount = 0;
        int xAxisZoomedCount = 0;
        QObject::connect(&plot, &xQwtPlot::scalesChanged, &plot, [&]() {
            ++scalesCount;
            order.append(QStringLiteral("scalesChanged"));
            if (destroyInScalesChanged && zoomer) {
                delete zoomer.data();
            }
        });
        QObject::connect(zoomer, &XAxisOnlyZoomer::xAxisZoomed, &plot, [&](const QRectF&) {
            ++xAxisZoomedCount;
            order.append(QStringLiteral("xAxisZoomed"));
        });

        QWidget* canvas = plot.canvas();
        const QPointF p0(canvas->width() * 0.20, canvas->height() * 0.50);
        const QPointF p1(canvas->width() * 0.70, canvas->height() * 0.50);
        // Start selection with Key_Return at p0 (setting cursor pos for offscreen), move to p1,
        // and finish selection via Key_Return so eventFilter(KeyPress) wraps end(true)!
        QCursor::setPos(canvas->mapToGlobal(p0.toPoint()));
        QKeyEvent retBegin(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(canvas, &retBegin);
        QMouseEvent moveEv(QEvent::MouseMove, p1, canvas->mapToGlobal(p1),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &moveEv);
        QKeyEvent retEnd(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(canvas, &retEnd);
        QApplication::processEvents();

        EXPECT_EQ(scalesCount, 1);
        const QwtInterval zoomedX = plot.axisInterval(QwtAxis::XBottom).normalized();
        EXPECT_LT(zoomedX.width(), 95.0);

        if (destroyInScalesChanged) {
            EXPECT_TRUE(zoomer.isNull());
            EXPECT_EQ(xAxisZoomedCount, 0) << "xAxisZoomed must NOT fire when scalesChanged destroyed zoomer";
            EXPECT_EQ(order, QStringList({QStringLiteral("scalesChanged")}));
            EXPECT_EQ(findHandleWidget(&plot, QwtAxis::XBottom), nullptr);
            EXPECT_TRUE(xHandles.isNull());
        } else {
            EXPECT_FALSE(zoomer.isNull());
            EXPECT_EQ(xAxisZoomedCount, 1);
            EXPECT_EQ(order, QStringList({QStringLiteral("scalesChanged"), QStringLiteral("xAxisZoomed")}));
        }
    }
}
