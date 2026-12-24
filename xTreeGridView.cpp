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

bool hasNextSibling(const QAbstractItemModel* model, const QModelIndex& index) {
    return index.row() + 1 < model->rowCount(index.parent());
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

    // 从顶层到当前行的祖先链（第 0 列）。
    QList<QModelIndex> chain;
    for (QModelIndex i = index.siblingAtColumn(0); i.isValid(); i = i.parent()) {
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
    const int right = rect.right() + 1;  // 单元格内容的起点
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
        const int x0 = right - (levels - lv) * indent;
        const int cx = x0 + indent / 2;
        if (lv < levels - 1) {
            // 祖先还有后续兄弟：竖线贯穿本行。
            if (hasNextSibling(model, node)) {
                dotV(cx, top, bottom);
            }
            continue;
        }
        // 本行自己的格：上半段接上一行（整棵树的第一行除外），有后续兄弟时下半段继续向下。
        const bool first_in_tree = !node.parent().isValid() && node.row() == 0;
        dotV(cx, first_in_tree ? cy : top, hasNextSibling(model, node) ? bottom : cy);
        dotH(cx, right - 2, cy);
        if (model->hasChildren(node)) {
            const int half = kExpanderBoxSize / 2;
            const QRect box(cx - half, cy - half, kExpanderBoxSize, kExpanderBoxSize);
            painter->fillRect(box, colors.fill);
            painter->setPen(colors.frame);
            painter->drawRect(box.adjusted(0, 0, -1, -1));
            painter->setPen(colors.sign);
            painter->drawLine(cx - 2, cy, cx + 2, cy);
            if (!view->isExpanded(node)) {
                painter->drawLine(cx, cy - 2, cx, cy + 2);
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
