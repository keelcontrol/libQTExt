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
//  9. 隐藏的末尾兄弟不算“后续兄弟”：前一个兄弟的竖线停在中线，祖先格也不贯穿。
// 10. setRootIndex 显示子树时，层级从视图根算起，视图第一行上方没有线。
// 11. 从右到左布局时分支区在内容右侧，横线朝内容（左）伸。
// 12. 非默认缩进和水平滚动下几何仍对。
// 取样按 devicePixelRatio 把逻辑坐标映射到抓图的物理像素：CMake 里同一可执行文件还以
// QT_SCALE_FACTOR=1.5 / 2 各跑一遍（tree_grid_dpi150 / tree_grid_dpi200）。
#include "xTreeGridView.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QHeaderView>
#include <QImage>
#include <QPainter>
#include <QScrollBar>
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

// 抓图：按逻辑坐标取样，取逻辑像素中心落在的那个物理像素。
struct Shot {
    QImage img;
    qreal dpr = 1.0;
    QRgb pixel(int x, int y) const {
        return img.pixel(static_cast<int>((x + 0.5) * dpr), static_cast<int>((y + 0.5) * dpr));
    }
};

Shot shotOf(QWidget* w) {
    QApplication::processEvents();
    const QPixmap pm = w->grab();
    return {pm.toImage().convertToFormat(QImage::Format_RGB32), pm.devicePixelRatio()};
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

    Shot grab() { return shotOf(view_->viewport()); }

    // 某行第 level 格（0 = 视图根下第一层）的中线 x，以及该行的上下边界、中线 y。
    // LTR 时格在内容左侧，RTL 时在内容右侧。
    struct Geo {
        int cx;
        int top;
        int bottom;
        int cy;
    };
    Geo geo(const QModelIndex& index, int level) const {
        const QRect r = view_->visualRect(index);
        int depth = 0;
        for (QModelIndex p = index.parent(); p.isValid() && p != view_->rootIndex(); p = p.parent()) {
            ++depth;
        }
        const int indent = view_->indentation();
        const int x0 = view_->isRightToLeft() ? r.right() + 1 + (depth - level) * indent
                                              : r.left() - (depth + 1 - level) * indent;
        return {x0 + indent / 2, r.top(), r.bottom(), r.top() + r.height() / 2};
    }

    QColor lineColor(bool selected = false) const {
        return xTreeGrid::branchColors(view_.get(), selected).line;
    }

    std::unique_ptr<QStandardItemModel> model_;
    std::unique_ptr<xTreeGridView> view_;
};

int countColor(const Shot& img, int x, int y0, int y1, const QColor& c) {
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

    Shot img = grab();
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
    const Shot img = grab();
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
    const Shot img = grab();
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

// 固定逻辑坐标，交点奇偶不再取决于系统字体和行高。
TEST_F(TreeGrid, JunctionKeepsVerticalDotPhaseInBothDirections) {
    view_->setIndentation(18);
    view_->expand(findRow(model_.get(), QStringLiteral("A")));
    const qreal dpr = view_->devicePixelRatioF();
    for (bool rtl : {false, true}) {
        view_->setLayoutDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);
        for (int cx : {36, 37}) {
            for (int cy : {20, 21}) {
                for (bool last : {false, true}) {
                    SCOPED_TRACE(::testing::Message() << rtl << " " << cx << " " << cy << " " << last);
                    const auto index = findRow(model_.get(), last ? QStringLiteral("A3") : QStringLiteral("A1"));
                    const QRect rect(cx - (rtl ? 9 : 27), cy - 7, 36, 14);
                    Shot shot{QImage(qRound(80 * dpr), qRound(48 * dpr), QImage::Format_RGB32), dpr};
                    shot.img.setDevicePixelRatio(dpr);
                    shot.img.fill(Qt::white);
                    QPainter painter(&shot.img);
                    xTreeGrid::paintBranches(view_.get(), &painter, rect, index);
                    painter.end();

                    for (int y = rect.top(); y <= rect.bottom(); ++y) {
                        const bool dot = y % 2 == 0 && (!last || y <= cy);
                        EXPECT_EQ(QColor(shot.pixel(cx, y)), dot ? lineColor() : QColor(Qt::white)) << y;
                    }
                    const int edge = rtl ? rect.left() : rect.right();
                    for (int x = cx + (rtl ? -1 : 1); rect.contains(x, cy); x += (rtl ? -1 : 1)) {
                        const bool dot = x != edge && (x + cy) % 2 == 0;
                        EXPECT_EQ(QColor(shot.pixel(x, cy)), dot ? lineColor() : QColor(Qt::white)) << x;
                    }
                }
            }
        }
    }
}

TEST_F(TreeGrid, AncestorWithoutNextSiblingDrawsNoPassThroughLine) {
    const QModelIndex b = findRow(model_.get(), QStringLiteral("B"));
    view_->expand(b);
    const Shot img = grab();
    // B 后面还有 C，所以 B1 在顶层格有贯穿竖线。
    const Geo b1_top = geo(findRow(model_.get(), QStringLiteral("B1")), 0);
    EXPECT_GT(countColor(img, b1_top.cx, b1_top.top, b1_top.bottom, lineColor()), 0);

    // 去掉 C，B 成为最后一个顶层行：B1 的顶层格不再有竖线。
    model_->removeRow(2);
    view_->expand(findRow(model_.get(), QStringLiteral("B")));
    const Shot img2 = grab();
    const Geo b1_top2 = geo(findRow(model_.get(), QStringLiteral("B1")), 0);
    EXPECT_EQ(countColor(img2, b1_top2.cx, b1_top2.top, b1_top2.bottom, lineColor()), 0);
}

TEST_F(TreeGrid, SelectedRowUsesHighlightLineColor) {
    view_->expand(findRow(model_.get(), QStringLiteral("A")));
    const QModelIndex a1 = findRow(model_.get(), QStringLiteral("A1"));
    view_->selectionModel()->select(a1, QItemSelectionModel::ClearAndSelect |
                                            QItemSelectionModel::Rows);
    const Shot img = grab();
    const Geo g = geo(a1, 1);
    ASSERT_NE(lineColor(true), lineColor(false));
    EXPECT_GT(countColor(img, g.cx, g.top, g.bottom, lineColor(true)), 0);
    EXPECT_EQ(countColor(img, g.cx, g.top, g.bottom, lineColor(false)), 0);
}

TEST_F(TreeGrid, UndecoratedRootHasNoTopLevelSlot) {
    view_->setRootIsDecorated(false);
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    view_->expand(a);
    const Shot img = grab();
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

TEST_F(TreeGrid, HiddenTrailingSiblingIsNotANextSibling) {
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    view_->expand(a);
    view_->expand(findRow(model_.get(), QStringLiteral("A2")));
    view_->setRowHidden(2, a, true);  // 隐藏 A3：A2 成为 A 下最后一个可见子项
    const Shot img = grab();
    const QColor line = lineColor();

    const Geo a2 = geo(findRow(model_.get(), QStringLiteral("A2")), 1);
    EXPECT_GT(countColor(img, a2.cx, a2.top, a2.cy, line), 0);
    EXPECT_EQ(countColor(img, a2.cx, a2.cy + 1, a2.bottom, line), 0) << "A2 is now the last visible child";
    // A2a 在 A2 那一格（第 1 层）不再有贯穿竖线。
    const Geo a2a = geo(findRow(model_.get(), QStringLiteral("A2a")), 1);
    EXPECT_EQ(countColor(img, a2a.cx, a2a.top, a2a.bottom, line), 0);

    // 隐藏 C：B 成为最后一个可见顶层行，展开后 B1 的顶层格没有竖线。
    view_->setRowHidden(2, QModelIndex(), true);
    view_->expand(findRow(model_.get(), QStringLiteral("B")));
    const Shot img2 = grab();
    const Geo b1_top = geo(findRow(model_.get(), QStringLiteral("B1")), 0);
    EXPECT_EQ(countColor(img2, b1_top.cx, b1_top.top, b1_top.bottom, line), 0);
    const Geo b = geo(findRow(model_.get(), QStringLiteral("B")), 0);
    EXPECT_EQ(countColor(img2, b.cx, b.cy + 6, b.bottom, line), 0);
}

TEST_F(TreeGrid, HiddenLeadingRowsDoNotDrawLineAboveFirstVisibleRow) {
    view_->setRowHidden(0, QModelIndex(), true);  // 隐藏 A：B 成为视图第一行
    const Shot img = grab();
    const Geo b = geo(findRow(model_.get(), QStringLiteral("B")), 0);
    EXPECT_EQ(countColor(img, b.cx, b.top, b.cy - 6, lineColor()), 0);
}

TEST_F(TreeGrid, SubtreeRootCountsLevelsFromViewRoot) {
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    view_->setRootIndex(a);
    const QModelIndex a1 = findRow(model_.get(), QStringLiteral("A1"));
    const QRect r1 = view_->visualRect(a1);
    EXPECT_EQ(r1.left(), view_->indentation()) << "A1 is a top-level row of the view";
    const Shot img = grab();
    const QColor line = lineColor();
    const Geo g = geo(a1, 0);
    EXPECT_EQ(countColor(img, g.cx, g.top, g.cy - 1, line), 0) << "first row of the view: no line above";
    EXPECT_GT(countColor(img, g.cx, g.cy + 1, g.bottom, line), 0) << "A2 follows";
    // A2 有子项：视图第一层画展开框。
    const Geo g2 = geo(findRow(model_.get(), QStringLiteral("A2")), 0);
    EXPECT_EQ(QColor(img.pixel(g2.cx - 4, g2.cy)), xTreeGrid::branchColors(view_.get(), false).frame);
    const Geo g3 = geo(findRow(model_.get(), QStringLiteral("A3")), 0);
    EXPECT_EQ(countColor(img, g3.cx, g3.cy + 1, g3.bottom, line), 0) << "A3 is the last row under the root";
}

TEST_F(TreeGrid, RightToLeftMirrorsBranches) {
    view_->setLayoutDirection(Qt::RightToLeft);
    const QModelIndex a = findRow(model_.get(), QStringLiteral("A"));
    view_->expand(a);
    const Shot img = grab();
    const QColor line = lineColor();
    const auto colors = xTreeGrid::branchColors(view_.get(), false);

    const QModelIndex a1 = findRow(model_.get(), QStringLiteral("A1"));
    const QRect r1 = view_->visualRect(a1);
    const Geo g = geo(a1, 1);
    ASSERT_GT(g.cx, r1.right()) << "branch area is right of the cell content";
    // 横线朝内容（左侧）伸，右侧没有。
    int left = 0;
    int right = 0;
    for (int d = 2; d <= 7; ++d) {
        left += QColor(img.pixel(g.cx - d, g.cy)) == line ? 1 : 0;
        right += QColor(img.pixel(g.cx + d, g.cy)) == line ? 1 : 0;
    }
    EXPECT_GE(left, 2);
    EXPECT_EQ(right, 0);
    EXPECT_GE(countColor(img, g.cx, g.top, g.bottom, line), (g.bottom - g.top) / 2);
    // 祖先格（A 那一层）在更右侧：A 后面还有 B，贯穿竖线。
    const Geo g0 = geo(a1, 0);
    EXPECT_GT(g0.cx, g.cx);
    EXPECT_GE(countColor(img, g0.cx, g0.top, g0.bottom, line), (g0.bottom - g0.top) / 2);
    // A 自己的展开框（[-]）。
    const Geo ga = geo(a, 0);
    EXPECT_EQ(QColor(img.pixel(ga.cx + 4, ga.cy)), colors.frame);
    EXPECT_EQ(QColor(img.pixel(ga.cx - 4, ga.cy)), colors.frame);
    EXPECT_EQ(QColor(img.pixel(ga.cx, ga.cy - 2)), colors.fill);
    // 点展开框仍能收起。
    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(ga.cx, ga.cy));
    EXPECT_FALSE(view_->isExpanded(a));
}

TEST_F(TreeGrid, CustomIndentationAndHorizontalScroll) {
    view_->setIndentation(24);
    view_->header()->setStretchLastSection(false);
    view_->setColumnWidth(0, 500);
    view_->setColumnWidth(1, 300);
    view_->expand(findRow(model_.get(), QStringLiteral("A")));
    QApplication::processEvents();
    ASSERT_GT(view_->horizontalScrollBar()->maximum(), 20);
    view_->horizontalScrollBar()->setValue(6);  // 顶层格中线从 12 移到 6，仍在视口内
    const Shot img = grab();
    const QColor line = lineColor();
    const QModelIndex a1 = findRow(model_.get(), QStringLiteral("A1"));
    const Geo g = geo(a1, 1);
    EXPECT_GE(countColor(img, g.cx, g.top, g.bottom, line), (g.bottom - g.top) / 2);
    const Geo g0 = geo(a1, 0);
    EXPECT_EQ(g.cx - g0.cx, 24);
    EXPECT_GE(countColor(img, g0.cx, g0.top, g0.bottom, line), (g0.bottom - g0.top) / 2);
    const Geo ga = geo(findRow(model_.get(), QStringLiteral("A")), 0);
    EXPECT_EQ(QColor(img.pixel(ga.cx - 4, ga.cy)), xTreeGrid::branchColors(view_.get(), false).frame);
    QTest::mouseClick(view_->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(ga.cx, ga.cy));
    EXPECT_FALSE(view_->isExpanded(findRow(model_.get(), QStringLiteral("A"))));
}

TEST(TreeGridWidget, HiddenItemIsNotANextSibling) {
    ensureApplication();
    xTreeGridWidget tree;
    tree.setPalette(fixedPalette());
    tree.setHeaderHidden(true);
    tree.setFocusPolicy(Qt::NoFocus);
    auto* all = new QTreeWidgetItem(&tree, {QStringLiteral("All")});
    auto* s1 = new QTreeWidgetItem(all, {QStringLiteral("S1")});
    auto* s2 = new QTreeWidgetItem(all, {QStringLiteral("S2")});
    tree.expandItem(all);
    s2->setHidden(true);
    tree.resize(200, 120);
    tree.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&tree));
    const Shot img = shotOf(tree.viewport());
    const QRect r = tree.visualItemRect(s1);
    const int cx = r.left() - tree.indentation() + tree.indentation() / 2;
    const int cy = r.top() + r.height() / 2;
    const QColor line = xTreeGrid::branchColors(&tree, false).line;
    EXPECT_GT(countColor(img, cx, r.top(), cy, line), 0);
    EXPECT_EQ(countColor(img, cx, cy + 1, r.bottom(), line), 0);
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
    const Shot img = shotOf(tree.viewport());
    const auto colors = xTreeGrid::branchColors(&tree, false);

    const QRect r_all = tree.visualItemRect(all);
    const int cx0 = r_all.left() - tree.indentation() + tree.indentation() / 2;
    const int cy0 = r_all.top() + r_all.height() / 2;
    // “All” 默认折叠：[+]
    EXPECT_EQ(QColor(img.pixel(cx0, cy0 - 2)), colors.sign);

    tree.expandItem(all);
    QApplication::processEvents();
    const Shot img2 = shotOf(tree.viewport());
    const QRect r_s1 = tree.visualItemRect(all->child(0));
    const int cx1 = r_s1.left() - tree.indentation() + tree.indentation() / 2;
    EXPECT_GT(countColor(img2, cx1, r_s1.top(), r_s1.bottom(), colors.line), 0);
}

}  // namespace
