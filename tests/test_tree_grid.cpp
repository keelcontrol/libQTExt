// ***************************************************************
//  GTest coverage: xTreeGridView / xTreeGridWidget 的分支区绘制
// ***************************************************************
//
// 用固定调色板离屏抓图，按像素检查：
//  1. 有子项的行画展开框：折叠时是 [+]，展开后是 [-]；无子项的行不画框。
//  2. 子行的点状竖线：中间的子行贯穿整行，最后一个子行只画到行中线。
//  3. 祖先还有后续兄弟时，孙行在祖先那一格也画贯穿竖线；祖先是最后一个时不画。
//  4. 选中行改用高亮色画线。
//  5. rootIsDecorated(false) 时顶层行没有自己的格。
//  6. xTreeGridWidget（QTreeWidget）走同一套绘制。
//  7. 展开框的点击仍由 QTreeView 处理。
//  8. 点击不可选的分组行不清掉已有选择。
#include "xTreeGridView.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QHeaderView>
#include <QImage>
#include <QStandardItemModel>
#include <QStyleFactory>
#include <QTest>

#include <memory>

namespace {

void ensureApplication() {
    if (QApplication::instance() != nullptr) {
        return;
    }
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    static int argc = 1;
    static char arg0[] = "test_tree_grid";
    static char* argv[] = {arg0, nullptr};
    static QApplication app(argc, argv);
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
}

QPalette fixedPalette() {
    QPalette pal;
    pal.setColor(QPalette::Base, Qt::white);
    pal.setColor(QPalette::AlternateBase, Qt::white);
    pal.setColor(QPalette::Window, Qt::white);
    pal.setColor(QPalette::Text, Qt::black);
    pal.setColor(QPalette::Highlight, QColor(0, 0, 128));
    pal.setColor(QPalette::HighlightedText, Qt::white);
    return pal;
}

QList<QStandardItem*> makeRow(const QString& name) {
    return {new QStandardItem(name), new QStandardItem(name + QStringLiteral(" desc"))};
}

// A(3 个子项：A1, A2, A3；A2 下还有 A2a)、B(1 个子项 B1)、C(无子项)
std::unique_ptr<QStandardItemModel> makeModel() {
    auto model = std::make_unique<QStandardItemModel>(0, 2);
    auto a = makeRow(QStringLiteral("A"));
    auto a2 = makeRow(QStringLiteral("A2"));
    a2.first()->appendRow(makeRow(QStringLiteral("A2a")));
    a.first()->appendRow(makeRow(QStringLiteral("A1")));
    a.first()->appendRow(a2);
    a.first()->appendRow(makeRow(QStringLiteral("A3")));
    auto b = makeRow(QStringLiteral("B"));
    b.first()->appendRow(makeRow(QStringLiteral("B1")));
    model->appendRow(a);
    model->appendRow(b);
    model->appendRow(makeRow(QStringLiteral("C")));
    return model;
}

QModelIndex findRow(const QAbstractItemModel* m, const QString& text,
                    const QModelIndex& parent = QModelIndex()) {
    for (int r = 0; r < m->rowCount(parent); ++r) {
        const QModelIndex i = m->index(r, 0, parent);
        if (i.data().toString() == text) {
            return i;
        }
        const QModelIndex c = findRow(m, text, i);
        if (c.isValid()) {
            return c;
        }
    }
    return {};
}

class TreeGrid : public ::testing::Test {
  protected:
    void SetUp() override {
        ensureApplication();
        model_ = makeModel();
        view_ = std::make_unique<xTreeGridView>();
        view_->setPalette(fixedPalette());
        view_->setAlternatingRowColors(false);
        // 当前项的焦点底色会叠在分支区上，像素检查时不要焦点。
        view_->setFocusPolicy(Qt::NoFocus);
        view_->setModel(model_.get());
        view_->resize(360, 260);
        view_->show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(view_.get()));
    }

    void TearDown() override {
        view_.reset();
        model_.reset();
    }

    QImage grab() {
        QApplication::processEvents();
        return view_->viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    }

    // 某行第 level 格（0 = 顶层）的中线 x，以及该行的上下边界、中线 y。
    struct Geo {
        int cx;
        int top;
        int bottom;
        int cy;
    };
    Geo geo(const QModelIndex& index, int level) const {
        const QRect r = view_->visualRect(index);
        int depth = 0;
        for (QModelIndex p = index.parent(); p.isValid(); p = p.parent()) {
            ++depth;
        }
        const int indent = view_->indentation();
        const int x0 = r.left() - (depth + 1 - level) * indent;
        return {x0 + indent / 2, r.top(), r.bottom(), r.top() + r.height() / 2};
    }

    QColor lineColor(bool selected = false) const {
        return xTreeGrid::branchColors(view_.get(), selected).line;
    }

    std::unique_ptr<QStandardItemModel> model_;
    std::unique_ptr<xTreeGridView> view_;
};

int countColor(const QImage& img, int x, int y0, int y1, const QColor& c) {
    int n = 0;
    for (int y = y0; y <= y1; ++y) {
        if (QColor(img.pixel(x, y)) == c) {
            ++n;
        }
    }
    return n;
}

TEST_F(TreeGrid, CollapsedParentShowsPlusBoxAndExpandedShowsMinus) {
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    const auto colors = xTreeGrid::branchColors(view_.get(), false);

    QImage img = grab();
    Geo g = geo(a, 0);
    EXPECT_EQ(QColor(img.pixel(g.cx - 4, g.cy)), colors.frame) << "box left edge";
    EXPECT_EQ(QColor(img.pixel(g.cx + 4, g.cy)), colors.frame) << "box right edge";
    EXPECT_EQ(QColor(img.pixel(g.cx - 2, g.cy)), colors.sign) << "horizontal stroke";
    EXPECT_EQ(QColor(img.pixel(g.cx, g.cy - 2)), colors.sign) << "vertical stroke of +";

    view_->expand(a);
    img = grab();
    g = geo(a, 0);
    EXPECT_EQ(QColor(img.pixel(g.cx - 2, g.cy)), colors.sign);
    EXPECT_EQ(QColor(img.pixel(g.cx, g.cy - 2)), colors.fill) << "expanded box is [-]";
}

TEST_F(TreeGrid, LeafRowHasNoBoxButHasConnector) {
    const QModelIndex c = findRow(model_.get(), QStringLiteral("C"));
    const QImage img = grab();
    const Geo g = geo(c, 0);
    const auto colors = xTreeGrid::branchColors(view_.get(), false);
    for (int dy = -4; dy <= 4; ++dy) {
        EXPECT_NE(QColor(img.pixel(g.cx - 4, g.cy + dy)), colors.frame);
    }
    // C 是最后一个顶层行：竖线只到中线，下面没有。
    EXPECT_GT(countColor(img, g.cx, g.top, g.cy, lineColor()), 0);
    EXPECT_EQ(countColor(img, g.cx, g.cy + 1, g.bottom, lineColor()), 0);
}

TEST_F(TreeGrid, ChildLinesRunThroughMiddleRowsAndStopAtLastChild) {
    view_->expand(findRow(model_.get(), QStringLiteral("A")));
    const QImage img = grab();
    const QColor line = lineColor();

    const Geo a1 = geo(findRow(model_.get(), QStringLiteral("A1")), 1);
    const int a1_dots = countColor(img, a1.cx, a1.top, a1.bottom, line);
    EXPECT_GE(a1_dots, (a1.bottom - a1.top) / 2) << "middle child: dotted line spans the row";
    // 点阵：相邻两个像素不会同时是线色。
    for (int y = a1.top; y < a1.bottom; ++y) {
        EXPECT_FALSE(QColor(img.pixel(a1.cx, y)) == line && QColor(img.pixel(a1.cx, y + 1)) == line)
            << "y=" << y;
    }

    const Geo a3 = geo(findRow(model_.get(), QStringLiteral("A3")), 1);
    EXPECT_GT(countColor(img, a3.cx, a3.top, a3.cy, line), 0);
    EXPECT_EQ(countColor(img, a3.cx, a3.cy + 1, a3.bottom, line), 0) << "last child stops at center";

    // A 后面还有 B：A 的子行在顶层那一格也有贯穿竖线。
    const Geo a1_top = geo(findRow(model_.get(), QStringLiteral("A1")), 0);
    EXPECT_GE(countColor(img, a1_top.cx, a1_top.top, a1_top.bottom, line),
              (a1_top.bottom - a1_top.top) / 2);
    // 水平连接线从中线伸向单元格。
    int h = 0;
    for (int x = a1.cx; x < a1.cx + 8; ++x) {
        h += QColor(img.pixel(x, a1.cy)) == line ? 1 : 0;
    }
    EXPECT_GE(h, 3);
}

TEST_F(TreeGrid, AncestorWithoutNextSiblingDrawsNoPassThroughLine) {
    const QModelIndex b = findRow(model_.get(), QStringLiteral("B"));
    view_->expand(b);
    const QImage img = grab();
    // B 后面还有 C，所以 B1 在顶层格有贯穿竖线。
    const Geo b1_top = geo(findRow(model_.get(), QStringLiteral("B1")), 0);
    EXPECT_GT(countColor(img, b1_top.cx, b1_top.top, b1_top.bottom, lineColor()), 0);

    // 去掉 C，B 成为最后一个顶层行：B1 的顶层格不再有竖线。
    model_->removeRow(2);
    view_->expand(findRow(model_.get(), QStringLiteral("B")));
    const QImage img2 = grab();
    const Geo b1_top2 = geo(findRow(model_.get(), QStringLiteral("B1")), 0);
    EXPECT_EQ(countColor(img2, b1_top2.cx, b1_top2.top, b1_top2.bottom, lineColor()), 0);
}

TEST_F(TreeGrid, SelectedRowUsesHighlightLineColor) {
    view_->expand(findRow(model_.get(), QStringLiteral("A")));
    const QModelIndex a1 = findRow(model_.get(), QStringLiteral("A1"));
    view_->selectionModel()->select(a1, QItemSelectionModel::ClearAndSelect |
                                            QItemSelectionModel::Rows);
    const QImage img = grab();
    const Geo g = geo(a1, 1);
    ASSERT_NE(lineColor(true), lineColor(false));
    EXPECT_GT(countColor(img, g.cx, g.top, g.bottom, lineColor(true)), 0);
    EXPECT_EQ(countColor(img, g.cx, g.top, g.bottom, lineColor(false)), 0);
}

TEST_F(TreeGrid, UndecoratedRootHasNoTopLevelSlot) {
    view_->setRootIsDecorated(false);
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    view_->expand(a);
    const QImage img = grab();
    const auto colors = xTreeGrid::branchColors(view_.get(), false);
    // 顶层行左边没有缩进格，也就没有展开框；子行的格紧贴左侧。
    const QRect ra = view_->visualRect(a);
    EXPECT_LE(ra.left(), 1);
    const QModelIndex a1 = findRow(model_.get(), QStringLiteral("A1"));
    const QRect r1 = view_->visualRect(a1);
    const int cx = r1.left() - view_->indentation() + view_->indentation() / 2;
    EXPECT_GT(countColor(img, cx, r1.top(), r1.bottom(), colors.line), 0);
}

TEST_F(TreeGrid, ClickingExpanderTogglesNode) {
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    ASSERT_FALSE(view_->isExpanded(a));
    const Geo g = geo(a, 0);
    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(g.cx, g.cy));
    EXPECT_TRUE(view_->isExpanded(a));
    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(g.cx, g.cy));
    EXPECT_FALSE(view_->isExpanded(a));
}

TEST_F(TreeGrid, ClickingNonSelectableGroupRowKeepsSelection) {
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    view_->expand(a);
    model_->itemFromIndex(a)->setFlags(Qt::ItemIsEnabled);  // 分组行：不可选
    const QModelIndex a1 = findRow(model_.get(), QStringLiteral("A1"));
    const QModelIndex c = findRow(model_.get(), QStringLiteral("C"));
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier,
                      view_->visualRect(a1).center());
    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      view_->visualRect(c).center());
    ASSERT_EQ(view_->selectionModel()->selectedRows().size(), 2);

    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier,
                      view_->visualRect(a).center());
    EXPECT_EQ(view_->selectionModel()->selectedRows().size(), 2);
    QTest::mouseDClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier,
                       view_->visualRect(a).center());
    EXPECT_EQ(view_->selectionModel()->selectedRows().size(), 2);
    EXPECT_FALSE(view_->isExpanded(a)) << "double-click still toggles the group";

    // 可选行照常：普通点击换成只选这一行。
    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier,
                      view_->visualRect(c).center());
    EXPECT_EQ(view_->selectionModel()->selectedRows().size(), 1);
}

TEST(TreeGridWidget, SharesBranchPainting) {
    ensureApplication();
    xTreeGridWidget tree;
    tree.setPalette(fixedPalette());
    tree.setHeaderHidden(true);
    tree.setFocusPolicy(Qt::NoFocus);
    auto* all = new QTreeWidgetItem(&tree, {QStringLiteral("All")});
    new QTreeWidgetItem(all, {QStringLiteral("S1")});
    new QTreeWidgetItem(all, {QStringLiteral("MyProject")});
    tree.resize(200, 120);
    tree.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&tree));
    QApplication::processEvents();
    const QImage img = tree.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    const auto colors = xTreeGrid::branchColors(&tree, false);

    const QRect r_all = tree.visualItemRect(all);
    const int cx0 = r_all.left() - tree.indentation() + tree.indentation() / 2;
    const int cy0 = r_all.top() + r_all.height() / 2;
    // “All” 默认折叠：[+]
    EXPECT_EQ(QColor(img.pixel(cx0, cy0 - 2)), colors.sign);

    tree.expandItem(all);
    QApplication::processEvents();
    const QImage img2 = tree.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    const QRect r_s1 = tree.visualItemRect(all->child(0));
    const int cx1 = r_s1.left() - tree.indentation() + tree.indentation() / 2;
    EXPECT_GT(countColor(img2, cx1, r_s1.top(), r_s1.bottom(), colors.line), 0);
}

}  // namespace
