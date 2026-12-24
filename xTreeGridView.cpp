// ***************************************************************
//  xTreeGridView   version:  1.0   -  date:  2026/12/24
//  -------------------------------------------------------------
//  Yongming Wang(wangym@gmail.com)
//  -------------------------------------------------------------
//  This file is a part of project libQTExt.
//  Copyright (C) 2026 - All Rights Reserved
// ***************************************************************
//
// ***************************************************************
#include "xTreeGridView.h"

#include <QItemSelectionModel>
#include <QPainter>

namespace xTreeGrid {

namespace {

// 按 8 位分量混色：结果就是实际画到 32 位图像上的颜色。
QColor mix(const QColor& a, const QColor& b, double t) {
    auto ch = [t](int x, int y) { return qRound(x * (1.0 - t) + y * t); };
    return QColor(ch(a.red(), b.red()), ch(a.green(), b.green()), ch(a.blue(), b.blue()));
}

// 只看视图里可见的兄弟：被 setRowHidden / QTreeWidgetItem::setHidden 隐藏的行不算，
// 否则隐藏了末尾兄弟后，前一个兄弟的竖线还会一直画到底。
bool hasVisibleSiblingAfter(const QTreeView* view, const QModelIndex& index) {
    const QModelIndex parent = index.parent();
    const int rows = view->model()->rowCount(parent);
    for (int r = index.row() + 1; r < rows; ++r) {
        if (!view->isRowHidden(r, parent)) {
            return true;
        }
    }
    return false;
}

bool hasVisibleSiblingBefore(const QTreeView* view, const QModelIndex& index) {
    const QModelIndex parent = index.parent();
    for (int r = index.row() - 1; r >= 0; --r) {
        if (!view->isRowHidden(r, parent)) {
            return true;
        }
    }
    return false;
}

}  // namespace

BranchColors branchColors(const QTreeView* view, bool selected) {
    const QPalette& pal = view->palette();
    const QColor base = pal.color(QPalette::Base);
    const QColor text = pal.color(QPalette::Text);
    BranchColors c;
    c.line = selected ? mix(pal.color(QPalette::Highlight), pal.color(QPalette::HighlightedText), 0.7)
                      : mix(base, text, 0.45);
    c.frame = mix(base, text, 0.55);
    c.sign = mix(base, text, 0.85);
    c.fill = base;
    return c;
}

void paintBranches(const QTreeView* view, QPainter* painter, const QRect& rect,
                   const QModelIndex& index) {
    const QAbstractItemModel* model = view->model();
    const int indent = view->indentation();
    if (model == nullptr || indent <= 0 || !index.isValid()) {
        return;
    }

    // 从视图根（rootIndex，setRootIndex 显示子树时不是模型根）下的第一层到当前行的祖先链（第 0 列）。
    const QModelIndex root = view->rootIndex().isValid() ? view->rootIndex().siblingAtColumn(0)
                                                         : QModelIndex();
    QList<QModelIndex> chain;
    for (QModelIndex i = index.siblingAtColumn(0); i.isValid() && i != root; i = i.parent()) {
        chain.prepend(i);
    }
    // 不装饰根时顶层行没有自己的缩进格。
    const int levels = static_cast<int>(chain.size()) - (view->rootIsDecorated() ? 0 : 1);
    if (levels <= 0) {
        return;
    }

    const bool selected =
        view->selectionModel() != nullptr && view->selectionModel()->isSelected(chain.last());
    const BranchColors colors = branchColors(view, selected);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    // 全部用逻辑像素的 fillRect 画：高 DPI（含 150% 这类小数倍率）下按倍率整块放大，
    // 不会像 1 物理像素的细笔那样落在逻辑像素中间或缺线。
    // 从右到左布局时分支区在内容右侧：本行的格贴着 rect 左边，祖先的格依次往右，横线朝左。
    const bool rtl = view->layoutDirection() == Qt::RightToLeft;
    const int top = rect.top();
    const int bottom = rect.bottom();
    const int cy = rect.top() + rect.height() / 2;

    // 点阵按视口坐标取奇偶，相邻行的竖线能接成一条。
    auto dotV = [&](int x, int y0, int y1) {
        for (int y = y0; y <= y1; ++y) {
            if ((y & 1) == 0) {
                painter->fillRect(x, y, 1, 1, colors.line);
            }
        }
    };
    auto dotH = [&](int x0, int x1, int y) {
        for (int x = x0; x <= x1; ++x) {
            if (((x + y) & 1) == 0) {
                painter->fillRect(x, y, 1, 1, colors.line);
            }
        }
    };

    for (int lv = 0; lv < levels; ++lv) {
        const QModelIndex& node = chain[chain.size() - levels + lv];
        // 第 lv 层的格：LTR 从内容起点往左数，RTL 从内容终点往右数。
        const int steps_from_content = levels - 1 - lv;
        const int x0 = rtl ? rect.left() + steps_from_content * indent
                           : rect.right() + 1 - (steps_from_content + 1) * indent;
        const int cx = x0 + indent / 2;
        if (lv < levels - 1) {
            // 祖先还有可见的后续兄弟：竖线贯穿本行。
            if (hasVisibleSiblingAfter(view, node)) {
                dotV(cx, top, bottom);
            }
            continue;
        }
        // 本行自己的格：上半段接上一行（视图里第一行除外），有可见的后续兄弟时下半段继续向下。
        const bool first_in_view = node.parent() == root && !hasVisibleSiblingBefore(view, node);
        dotV(cx, first_in_view ? cy : top, hasVisibleSiblingAfter(view, node) ? bottom : cy);
        // 中心列只由竖线取点，避免横线在奇数行补点。靠内容一侧仍留 1 像素。
        if (rtl) {
            dotH(rect.left() + 1, cx - 1, cy);
        } else {
            dotH(cx + 1, rect.right() - 1, cy);
        }
        if (model->hasChildren(node)) {
            const int half = kExpanderBoxSize / 2;
            const QRect box(cx - half, cy - half, kExpanderBoxSize, kExpanderBoxSize);
            painter->fillRect(box, colors.frame);
            painter->fillRect(box.adjusted(1, 1, -1, -1), colors.fill);
            painter->fillRect(cx - 2, cy, 5, 1, colors.sign);
            if (!view->isExpanded(node)) {
                painter->fillRect(cx, cy - 2, 1, 5, colors.sign);
            }
        }
    }
    painter->restore();
}

bool keepsSelection(const QModelIndex& index) {
    return index.isValid() && !index.flags().testFlag(Qt::ItemIsSelectable);
}

}  // namespace xTreeGrid

xTreeGridView::xTreeGridView(QWidget* parent) : xTreeView(parent) {
    setIndentation(18);
    setRootIsDecorated(true);
    setUniformRowHeights(true);
    setAllColumnsShowFocus(true);
}

void xTreeGridView::drawBranches(QPainter* painter, const QRect& rect,
                                 const QModelIndex& index) const {
    xTreeGrid::paintBranches(this, painter, rect, index);
}

QItemSelectionModel::SelectionFlags xTreeGridView::selectionCommand(const QModelIndex& index,
                                                                    const QEvent* event) const {
    if (xTreeGrid::keepsSelection(index)) {
        return QItemSelectionModel::NoUpdate;
    }
    return xTreeView::selectionCommand(index, event);
}

xTreeGridWidget::xTreeGridWidget(QWidget* parent) : QTreeWidget(parent) {
    setIndentation(18);
    setRootIsDecorated(true);
    setUniformRowHeights(true);
    setAllColumnsShowFocus(true);
}

void xTreeGridWidget::drawBranches(QPainter* painter, const QRect& rect,
                                   const QModelIndex& index) const {
    xTreeGrid::paintBranches(this, painter, rect, index);
}

QItemSelectionModel::SelectionFlags xTreeGridWidget::selectionCommand(const QModelIndex& index,
                                                                      const QEvent* event) const {
    if (xTreeGrid::keepsSelection(index)) {
        return QItemSelectionModel::NoUpdate;
    }
    return QTreeWidget::selectionCommand(index, event);
}
