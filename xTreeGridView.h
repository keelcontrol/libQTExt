#pragma once
// ***************************************************************
//  xTreeGridView   version:  1.0   -  date:  2026/12/24
//  -------------------------------------------------------------
//  Yongming Wang(wangym@gmail.com)
//  -------------------------------------------------------------
//  This file is a part of project libQTExt.
//  Copyright (C) 2026 - All Rights Reserved
// ***************************************************************
//
// 多列树表（Tree Grid）：经典的 [+]/[-] 展开框加点状连接线。
//
//  - xTreeGridView   基于 xTreeView（保留 setColumnWidthRatios），配合自定义模型使用。
//  - xTreeGridWidget 基于 QTreeWidget，给用 QTreeWidgetItem 建树的界面直接替换。
//
// 两者都重写 drawBranches()，共用 xTreeGrid::paintBranches()：分支区完全自己画，
// 与当前 QStyle、样式表（含 ::branch 规则）无关，windows11 / Fusion 等样式下外观一致。
// 点击展开框、键盘左右键展开收起等交互仍由 QTreeView 原生处理。
// 分组行通常不可选（没有 Qt::ItemIsSelectable）：点击、双击这类行只展开/收起，
// 不会清掉已选中的行（selectionCommand 返回 NoUpdate）。
// ***************************************************************
#include "xTreeView.h"

#include <QColor>
#include <QTreeWidget>

class QPainter;

namespace xTreeGrid {

/// 分支区三种颜色。默认取视图调色板：Base 与 Text 按比例混合；
/// 选中行改用 Highlight 与 HighlightedText 混合，整行高亮时连接线仍然看得见。
struct BranchColors {
    QColor line;   ///< 点状连接线
    QColor frame;  ///< 展开框边框
    QColor sign;   ///< 展开框里的 +/- 号
    QColor fill;   ///< 展开框底色
};

BranchColors branchColors(const QTreeView* view, bool selected);

/// 展开框边长（逻辑像素，奇数，便于 +/- 居中）。
constexpr int kExpanderBoxSize = 9;

/// 在 rect（QTreeView::drawBranches 给出的缩进区）里画 index 所在行的连接线与展开框。
void paintBranches(const QTreeView* view, QPainter* painter, const QRect& rect,
                   const QModelIndex& index);

/// 不可选的行（分组行）不改变选择；其余交给视图默认逻辑。
bool keepsSelection(const QModelIndex& index);

}  // namespace xTreeGrid

class xTreeGridView : public xTreeView {
    Q_OBJECT

  public:
    explicit xTreeGridView(QWidget* parent = nullptr);

  protected:
    void drawBranches(QPainter* painter, const QRect& rect,
                      const QModelIndex& index) const override;
    QItemSelectionModel::SelectionFlags selectionCommand(
        const QModelIndex& index, const QEvent* event = nullptr) const override;
};

class xTreeGridWidget : public QTreeWidget {
    Q_OBJECT

  public:
    explicit xTreeGridWidget(QWidget* parent = nullptr);

  protected:
    void drawBranches(QPainter* painter, const QRect& rect,
                      const QModelIndex& index) const override;
    QItemSelectionModel::SelectionFlags selectionCommand(
        const QModelIndex& index, const QEvent* event = nullptr) const override;
};
