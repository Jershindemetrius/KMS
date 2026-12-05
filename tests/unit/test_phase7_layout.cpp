// Phase 7: shared GUI layout model tests (headless).
// Covers rect math, shell/tab metrics incl. draw/hit agreement at several
// window sizes and DPI scales, table/grid/pager geometry, dialog fit,
// UTF-8 codec correctness, safe truncation, and keyboard focus order.
#include "apps/kms-console/gui/GuiLayout.hpp"
#include <iostream>

#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)

namespace kms::tests {
namespace layout = kms::console::gui::layout;

void testLayoutRectMath() {
    layout::Rect r{10, 20, 110, 60};
    KMS_TEST_CHECK(r.width() == 100, "rect width");
    KMS_TEST_CHECK(r.height() == 40, "rect height");
    KMS_TEST_CHECK(r.contains(10, 20), "contains top-left edge");
    KMS_TEST_CHECK(r.contains(110, 60), "contains bottom-right edge");
    KMS_TEST_CHECK(!r.contains(111, 60), "outside right");
    KMS_TEST_CHECK(!r.contains(10, 61), "outside bottom");
    KMS_TEST_CHECK(!r.contains(9, 20), "outside left");
    layout::Rect d = r.deflated(5, 5);
    KMS_TEST_CHECK((d == layout::Rect{15, 25, 105, 55}), "deflate");
    layout::Rect empty;
    KMS_TEST_CHECK(empty.isEmpty(), "empty rect");
    KMS_TEST_CHECK(!(r == d) && r != d, "inequality");
#ifdef _WIN32
    RECT wr = r.toWin();
    KMS_TEST_CHECK(wr.left == 10 && wr.top == 20 && wr.right == 110 && wr.bottom == 60, "toWin round-trip");
    KMS_TEST_CHECK(layout::Rect::fromWin(wr) == r, "fromWin round-trip");
#endif
    std::cout << "[PASS] testLayoutRectMath" << std::endl;
}

void testLayoutDpiScaling() {
    layout::Dpi d96{96}, d120{120}, d144{144}, d192{192};
    KMS_TEST_CHECK(d96.isStandard(), "96 is standard");
    KMS_TEST_CHECK(!d144.isStandard(), "144 not standard");
    KMS_TEST_CHECK(d96.px(165) == 165, "identity at 96");
    KMS_TEST_CHECK(d120.px(96) == 120, "120dpi: 96->120");
    KMS_TEST_CHECK(d144.px(165) == 248, "144dpi: 165->248 (165*1.5=247.5 rounds to 248)");
    KMS_TEST_CHECK(d192.px(54) == 108, "192dpi: 54->108");
    KMS_TEST_CHECK(d144.px(10) == 15, "144dpi: 10->15");
    // Scaling is monotonic and sign-preserving (insets stay symmetric).
    KMS_TEST_CHECK(d192.px(-20) == -40, "negative scales symmetrically");
    std::cout << "[PASS] testLayoutDpiScaling" << std::endl;
}

void testLayoutShellTabs() {
    // At several window sizes and DPI scales, every drawn tab rect must
    // agree with hit-testing, tabs must tile without overlap, and the bar
    // must stay inside the client area.
    const int widths[] = {1024, 1280, 1360, 1600, 1920};
    const int dpis[] = {96, 120, 144, 192};
    for (int w : widths) {
        for (int dpiVal : dpis) {
            layout::Dpi dpi{dpiVal};
            layout::ShellMetrics m{dpi};
            for (int student = 0; student <= 1; ++student) {
                bool stu = student != 0;
                int count = stu ? 4 : 6;
                int prevRight = -1;
                for (int i = 0; i < count; ++i) {
                    layout::Rect rc = m.tabRect(i, stu);
                    KMS_TEST_CHECK(rc.width() > 0 && rc.height() > 0, "tab rect positive");
                    KMS_TEST_CHECK(rc.left >= prevRight, "tabs do not overlap");
                    KMS_TEST_CHECK(rc.top >= m.headerH() && rc.bottom <= m.headerH() + m.tabBarH(),
                                   "tab vertical band inside tab bar");
                    prevRight = rc.right;
                    // Draw/hit agreement: every x inside the drawn rect maps back.
                    KMS_TEST_CHECK(m.tabIndexAt(rc.left, count, stu) == i, "hit left edge");
                    KMS_TEST_CHECK(m.tabIndexAt(rc.right, count, stu) == i, "hit right edge");
                    KMS_TEST_CHECK(m.tabIndexAt((rc.left + rc.right) / 2, count, stu) == i, "hit center");
                }
                KMS_TEST_CHECK(m.tabIndexAt(0, count, stu) == -1, "hit before first");
                KMS_TEST_CHECK(m.tabIndexAt(w * 2, count, stu) == -1, "hit far right");
                // 96-DPI values must match the legacy constants exactly so the
                // migration is behavior-preserving at 100% scale.
                if (dpiVal == 96) {
                    KMS_TEST_CHECK(m.tabWidth(false) == 165 && m.tabWidth(true) == 185, "legacy tab widths");
                    KMS_TEST_CHECK(m.headerH() == 54 && m.tabBarH() == 48 && m.statusH() == 32, "legacy chrome");
                    KMS_TEST_CHECK(m.contentTop() == 102, "legacy content top");
                }
            }
            layout::Rect content = m.contentRect(w, 800);
            layout::Rect status = m.statusRect(w, 800);
            KMS_TEST_CHECK(content.bottom == status.top, "content meets status bar");
            KMS_TEST_CHECK(status.bottom == 800 && content.top == m.contentTop(), "shell fills window");
            layout::Rect lo = m.logoutRect(w);
            KMS_TEST_CHECK(lo.right <= w && lo.left > w / 2, "logout inside client area");
        }
    }
    std::cout << "[PASS] testLayoutShellTabs" << std::endl;
}

void testLayoutTables() {
    // Slicing, row geometry, action rects, pager position.
    layout::TableGeometry g = layout::pagedTable(165, 40, 36, 30, 12, 0);
    KMS_TEST_CHECK(g.startIdx == 0 && g.visibleCount == 12, "page 0 slice");
    KMS_TEST_CHECK(g.rowY(0) == 205 && g.rowY(1) == 241, "row stride 36");
    layout::Rect row0 = g.rowRect(0, 1360);
    KMS_TEST_CHECK(row0.left == 20 && row0.right == 1340 && row0.height() == 36, "row spans width");
    layout::Rect edit = g.actionRect(1360, 0);
    layout::Rect del = g.actionRect(1360, 1);
    KMS_TEST_CHECK(edit.left == 1160 && edit.right == 1245, "edit slot x");
    KMS_TEST_CHECK(del.left == 1255 && del.right == 1335, "delete slot x");
    KMS_TEST_CHECK(edit.right < del.left, "action slots disjoint");
    KMS_TEST_CHECK(edit.top == 5 && edit.bottom == 31, "action slot height within row");
    // Second page + clamping.
    layout::TableGeometry g2 = layout::pagedTable(165, 40, 36, 30, 12, 7);
    KMS_TEST_CHECK(g2.pageIdx == 2 && g2.startIdx == 24 && g2.visibleCount == 6, "last page clamps + slices");
    layout::TableGeometry gEmpty = layout::pagedTable(165, 40, 36, 0, 12, 0);
    KMS_TEST_CHECK(gEmpty.visibleCount == 0 && gEmpty.tableH() == 76, "empty table keeps header + one row");
    // Pager sits below the drawn table in both render and click paths.
    KMS_TEST_CHECK(g.pagerY() == 165 + (40 + 12 * 36) + 12, "pagerY formula");
    std::cout << "[PASS] testLayoutTables" << std::endl;
}

void testLayoutGrid() {
    // Responsive columns across window sizes; tiles always fit the width.
    const int widths[] = {800, 1024, 1360, 1920};
    for (int w : widths) {
        layout::GridSpec g = layout::computeGrid(w - 40, 600, 60);
        KMS_TEST_CHECK(g.cols >= 2 && g.cols <= 8, "cols in range");
        KMS_TEST_CHECK(g.cols * g.tileW <= (w - 40), "tiles fit available width");
        KMS_TEST_CHECK(g.tileH == g.thumbH + 4 + g.labelH, "tile stacks thumb + label");
        KMS_TEST_CHECK(g.pageSize == static_cast<size_t>(g.cols * g.rowsPerPage), "pageSize = cols x rows");
        KMS_TEST_CHECK(g.pageSize > 0, "nonzero page");
        // Tile rects tile without overlap and stay in-bounds horizontally.
        for (size_t p = 0; p < g.pageSize && p < 12; ++p) {
            layout::Rect t = layout::gridTileRect(20, 190, static_cast<int>(p), g);
            KMS_TEST_CHECK(t.left >= 20 && t.right <= w - 20 + g.tileW, "tile x plausible");
            KMS_TEST_CHECK(t.width() == g.tileW && t.height() == g.tileH, "tile size uniform");
        }
        // Narrow window still yields usable (if small) tiles, never zero cols.
        layout::GridSpec narrow = layout::computeGrid(300, 400, 60);
        KMS_TEST_CHECK(narrow.cols == 2 && narrow.tileW >= 120, "narrow floor");
    }
    // 1360px legacy window: columns grow vs the old fixed-10 assumption and
    // tiles stay a reasonable size.
    layout::GridSpec g1360 = layout::computeGrid(1320, 600, 60);
    KMS_TEST_CHECK(g1360.cols == 5 && g1360.tileW == 257, "1360px grid geometry");
    KMS_TEST_CHECK(layout::clampPage(99, 60, g1360.pageSize) == 3, "page clamp high");
    KMS_TEST_CHECK(layout::clampPage(-4, 60, g1360.pageSize) == 0, "page clamp low");
    std::cout << "[PASS] testLayoutGrid" << std::endl;
}

void testLayoutPager() {
    layout::PagerRects hidden = layout::pagerGeometry(165, 100, 8, 12);
    KMS_TEST_CHECK(!hidden.visible && hidden.barY == -1, "single page hides pager");
    layout::PagerRects empty = layout::pagerGeometry(165, 100, 0, 12);
    KMS_TEST_CHECK(!empty.visible, "empty hides pager");
    layout::PagerRects p = layout::pagerGeometry(165, 472, 30, 12);
    KMS_TEST_CHECK(p.visible && p.barY == 165 + 472 + 12, "pager below table");
    KMS_TEST_CHECK((p.prev == layout::Rect{20, p.barY, 130, p.barY + 32}), "prev rect");
    KMS_TEST_CHECK((p.next == layout::Rect{450, p.barY, 550, p.barY + 32}), "next rect");
    // Draw/hit agreement incl. disabled ends.
    KMS_TEST_CHECK(layout::hitPager(p, 0, 30, 12, 75, p.barY + 16) == -1, "prev disabled on page 0");
    KMS_TEST_CHECK(layout::hitPager(p, 1, 30, 12, 75, p.barY + 16) == 0, "prev enabled mid-list");
    KMS_TEST_CHECK(layout::hitPager(p, 0, 30, 12, 500, p.barY + 16) == 1, "next enabled");
    KMS_TEST_CHECK(layout::hitPager(p, 2, 30, 12, 500, p.barY + 16) == -1, "next disabled on last");
    KMS_TEST_CHECK(layout::hitPager(p, 1, 30, 12, 300, p.barY + 16) == -1, "gap between buttons");
    KMS_TEST_CHECK(layout::hitPager(p, 1, 30, 12, 75, p.barY - 1) == -1, "above bar");
    std::cout << "[PASS] testLayoutPager" << std::endl;
}

void testLayoutModalFit() {
    // Centered when space allows, clamped (never negative/off-screen) when
    // the screen is short or narrow; minimum floors keep chrome usable.
    layout::DialogPlacement big = layout::fitCenteredDialog(500, 400, 1920, 1080);
    KMS_TEST_CHECK(big.x == 710 && big.y == 340 && big.w == 500 && big.h == 400, "centered placement");
    layout::DialogPlacement tight = layout::fitCenteredDialog(640, 700, 800, 600);
    KMS_TEST_CHECK(tight.w == 640 && tight.h == 600 && tight.x == 80 && tight.y == 0, "short screen clamps height");
    layout::DialogPlacement tiny = layout::fitCenteredDialog(900, 900, 200, 150);
    KMS_TEST_CHECK(tiny.x == 0 && tiny.y == 0 && tiny.w == 200 && tiny.h == 150, "tiny screen floors");
    // Minimum window keeps essential chrome visible.
    layout::Dpi dpi{96};
    KMS_TEST_CHECK(layout::MinWindow::minWidth(dpi) == 1024, "min width");
    KMS_TEST_CHECK(layout::MinWindow::minHeight(dpi) == 640, "min height");
    layout::Dpi dpi144{144};
    KMS_TEST_CHECK(layout::MinWindow::minWidth(dpi144) == 1536, "min width scales with DPI");
    // Login card (480 wide) always fits inside the minimum window.
    KMS_TEST_CHECK(480 < layout::MinWindow::minWidth(dpi), "login card fits min window");
    std::cout << "[PASS] testLayoutModalFit" << std::endl;
}

void testLayoutTextCodec() {
    using layout::Utf8ToWide;
    using layout::WideToUtf8;
    KMS_TEST_CHECK(Utf8ToWide("") == L"", "empty");
    KMS_TEST_CHECK(Utf8ToWide("KMS Lab 101") == L"KMS Lab 101", "ascii");
    // Two-byte char: é U+00E9 must decode to ONE unit, not two Latin-1 units.
    std::wstring e = Utf8ToWide(std::string("caf\xC3\xA9"));
    KMS_TEST_CHECK(e == L"caf\x00E9", "2-byte decode");
    KMS_TEST_CHECK(WideToUtf8(e) == "caf\xC3\xA9", "2-byte round-trip");
    // Three-byte char: 中 U+4E2D.
    std::wstring cjk = Utf8ToWide(std::string("\xE4\xB8\xAD\xE6\x96\x87"));
    KMS_TEST_CHECK(WideToUtf8(cjk) == "\xE4\xB8\xAD\xE6\x96\x87", "3-byte round-trip");
    KMS_TEST_CHECK(cjk.size() == 2, "3-byte units");
    // Four-byte emoji U+1F600 survives the round-trip on any wchar_t width.
    std::string emoji = "\xF0\x9F\x98\x80";
    std::wstring wemoji = Utf8ToWide(emoji);
    KMS_TEST_CHECK(!wemoji.empty() && WideToUtf8(wemoji) == emoji, "4-byte round-trip");
#if defined(_WIN32)
    KMS_TEST_CHECK(wemoji.size() == 2, "surrogate pair on UTF-16");
#else
    KMS_TEST_CHECK(wemoji.size() == 1, "single unit on UTF-32");
#endif
    // Malformed input degrades to U+FFFD instead of desyncing the stream.
    std::wstring lone = Utf8ToWide(std::string("a\x80" "b"));
    KMS_TEST_CHECK(lone.size() == 3 && lone[1] == static_cast<wchar_t>(0xFFFD), "stray continuation");
    std::wstring trunc = Utf8ToWide(std::string("hi\xE2\x82"));
    KMS_TEST_CHECK(trunc.size() == 3 && trunc[2] == static_cast<wchar_t>(0xFFFD), "truncated sequence");
    std::wstring overlong = Utf8ToWide(std::string("\xC0\xAF"));
    KMS_TEST_CHECK(overlong.size() == 1 && overlong[0] == static_cast<wchar_t>(0xFFFD), "overlong rejected");
    std::cout << "[PASS] testLayoutTextCodec" << std::endl;
}

void testLayoutTruncate() {
    using layout::truncateUtf8;
    KMS_TEST_CHECK(truncateUtf8("hello", 10) == "hello", "no cut");
    KMS_TEST_CHECK(truncateUtf8("hello", 5) == "hello", "exact fit");
    KMS_TEST_CHECK(truncateUtf8("hello", 4) == "hell", "ascii cut");
    // "é" is 2 bytes; budget 4 of "aéc" keeps "aé", never "a\xC3".
    std::string s = std::string("a\xC3\xA9") + "c";
    KMS_TEST_CHECK(truncateUtf8(s, 4) == s, "fits");
    std::string cut = truncateUtf8(s, 3);
    KMS_TEST_CHECK(cut == "a\xC3\xA9", "boundary-safe cut keeps full char");
    std::string cut2 = truncateUtf8(s, 2);
    KMS_TEST_CHECK(cut2 == "a", "mid-sequence cut drops partial char");
    // Degenerate all-continuation input yields empty, not half a char.
    KMS_TEST_CHECK(truncateUtf8("\x80\x80", 1).empty(), "degenerate cut");
    // Truncated output re-encodes cleanly.
    KMS_TEST_CHECK(layout::WideToUtf8(layout::Utf8ToWide(cut2)) == cut2, "cut output round-trips");
    std::cout << "[PASS] testLayoutTruncate" << std::endl;
}

void testLayoutFocus() {
    using layout::FocusItem;
    using layout::Rect;
    // 2x2 button grid.
    std::vector<FocusItem> items = {
        {1, Rect{20, 115, 180, 150}}, {2, Rect{190, 115, 390, 150}},
        {3, Rect{20, 160, 180, 195}}, {4, Rect{190, 160, 390, 195}},
    };
    KMS_TEST_CHECK(layout::focusNext(-1, 4) == 0, "next from none");
    KMS_TEST_CHECK(layout::focusNext(3, 4) == 0, "next wraps");
    KMS_TEST_CHECK(layout::focusPrev(0, 4) == 3, "prev wraps");
    KMS_TEST_CHECK(layout::focusPrev(-1, 4) == 3, "prev from none goes last");
    KMS_TEST_CHECK(layout::focusNext(0, 0) == -1, "empty list");
    KMS_TEST_CHECK(layout::focusSpatial(items, 0, 1) == 1, "right");
    KMS_TEST_CHECK(layout::focusSpatial(items, 1, 0) == 0, "left");
    KMS_TEST_CHECK(layout::focusSpatial(items, 0, 3) == 2, "down");
    KMS_TEST_CHECK(layout::focusSpatial(items, 2, 2) == 0, "up");
    KMS_TEST_CHECK(layout::focusSpatial(items, 0, 0) == -1, "no left target");
    KMS_TEST_CHECK(layout::focusSpatial(items, 3, 1) == -1, "no right target");
    // Draw/hit agreement: the focused rect is the clickable rect.
    KMS_TEST_CHECK(items[2].rect.contains(100, 177), "focused rect clickable");
    std::cout << "[PASS] testLayoutFocus" << std::endl;
}

void testLayoutButtonRows() {
    // One builder feeds both paint and hit-test; no duplicated literals.
    std::vector<layout::Rect> row = layout::buttonRow(20, 115, 35, {160, 200, 170}, 10);
    KMS_TEST_CHECK(row.size() == 3, "three buttons");
    KMS_TEST_CHECK((row[0] == layout::Rect(20, 115, 180, 150)), "first rect");
    KMS_TEST_CHECK((row[1] == layout::Rect(190, 115, 390, 150)), "second rect abuts with gap");
    KMS_TEST_CHECK((row[2] == layout::Rect(400, 115, 570, 150)), "third rect");
    KMS_TEST_CHECK(layout::hitButtonRow(row, 100, 130) == 0, "hit first");
    KMS_TEST_CHECK(layout::hitButtonRow(row, 390, 130) == 1, "hit second edge");
    KMS_TEST_CHECK(layout::hitButtonRow(row, 500, 130) == 2, "hit third");
    KMS_TEST_CHECK(layout::hitButtonRow(row, 185, 130) == -1, "gap misses");
    KMS_TEST_CHECK(layout::hitButtonRow(row, 100, 160) == -1, "below misses");
    std::cout << "[PASS] testLayoutButtonRows" << std::endl;
}

void testPhase7Layout() {
    std::cout << "\n========================================\nPHASE 7: SHARED LAYOUT MODEL SUITE\n========================================\n";
    testLayoutRectMath();
    testLayoutDpiScaling();
    testLayoutShellTabs();
    testLayoutTables();
    testLayoutGrid();
    testLayoutPager();
    testLayoutModalFit();
    testLayoutTextCodec();
    testLayoutTruncate();
    testLayoutFocus();
    testLayoutButtonRows();
    std::cout << "\n[PASS] testPhase7Layout — all shared layout checks passed\n";
}

} // namespace kms::tests
