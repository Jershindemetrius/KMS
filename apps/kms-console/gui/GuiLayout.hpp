#pragma once

// ========================================================================
// KMS Phase 7 — shared GUI layout model.
//
// A single source of truth for the rectangles the console draws AND the
// rectangles it hit-tests, so drawing and interaction can never drift
// apart. All geometry here is pure integer math over an explicit client
// size and DPI scale, which makes it unit-testable without a window.
//
// Conventions:
//  - All inputs/outputs are in physical pixels for the given Dpi.
//  - Base units below are authored at 96 DPI; callers scale with Dpi::px().
//  - Text conversion is UTF-8 <-> UTF-16 done correctly (multi-byte aware);
//    never byte-widen std::string into std::wstring.
// ========================================================================

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kms::console::gui::layout {

// ---------------------------------------------------------------- Rect --

struct Rect {
    int left{0};
    int top{0};
    int right{0};
    int bottom{0};

    constexpr int width() const { return right - left; }
    constexpr int height() const { return bottom - top; }
    constexpr bool contains(int x, int y) const {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
    constexpr bool isEmpty() const { return right <= left || bottom <= top; }
    constexpr Rect deflated(int dx, int dy) const {
        return Rect{left + dx, top + dy, right - dx, bottom - dy};
    }
    constexpr bool operator==(const Rect& o) const {
        return left == o.left && top == o.top && right == o.right && bottom == o.bottom;
    }
    constexpr bool operator!=(const Rect& o) const { return !(*this == o); }

#ifdef _WIN32
    RECT toWin() const {
        RECT r;
        r.left = left;
        r.top = top;
        r.right = right;
        r.bottom = bottom;
        return r;
    }
    static Rect fromWin(const RECT& r) { return Rect{r.left, r.top, r.right, r.bottom}; }
#endif
};

// ----------------------------------------------------------------- Dpi --

struct Dpi {
    int dpi{96}; // effective dots per inch; 96 == 100% scale

    constexpr float factor() const { return static_cast<float>(dpi) / 96.0f; }
    int px(int baseUnits) const {
        // Round-half-away to keep symmetric insets aligned.
        int scaled = static_cast<int>(static_cast<float>(baseUnits) * factor() + (baseUnits >= 0 ? 0.5f : -0.5f));
        return scaled;
    }
    constexpr bool isStandard() const { return dpi == 96; }

#ifdef _WIN32
    static int queryForWindow(void* hwnd) {
        // GetDpiForWindow exists on Win10 1607+; fall back to system DPI.
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32) {
            typedef UINT(WINAPI * GetDpiFn)(HWND);
            auto fn = reinterpret_cast<GetDpiFn>(GetProcAddress(user32, "GetDpiForWindow"));
            if (fn && hwnd) {
                UINT d = fn(static_cast<HWND>(hwnd));
                if (d >= 96 && d <= 480) return static_cast<int>(d);
            }
        }
        HDC dc = GetDC(nullptr);
        int d = 96;
        if (dc) {
            d = GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(nullptr, dc);
        }
        if (d < 96) d = 96;
        if (d > 480) d = 480;
        return d;
    }
#endif
};

// ------------------------------------------------------- Shell metrics --
// Base units at 96 DPI. The shell chrome (header, tabs, status bar) is the
// first surface migrated to DPI scaling; canvas content follows the same
// helpers as it is migrated, keeping draw and hit-test identical.

struct ShellMetrics {
    Dpi dpi;
    // Base units:
    static constexpr int kHeaderH = 54;
    static constexpr int kTabBarH = 48;
    static constexpr int kStatusH = 32;
    static constexpr int kTabWAdmin = 165;
    static constexpr int kTabWStudent = 185;
    static constexpr int kTabX0 = 20;
    static constexpr int kTabY0 = 60;
    static constexpr int kTabH = 36;
    static constexpr int kLogoutW = 100;

    int headerH() const { return dpi.px(kHeaderH); }
    int tabBarH() const { return dpi.px(kTabBarH); }
    int statusH() const { return dpi.px(kStatusH); }
    int contentTop() const { return headerH() + tabBarH(); } // == 102 @96

    static int tabWidthBase(bool student) { return student ? kTabWStudent : kTabWAdmin; }
    int tabWidth(bool student) const { return dpi.px(tabWidthBase(student)); }
    Rect tabRect(int index, bool student) const {
        int w = tabWidth(student);
        int x = dpi.px(kTabX0) + index * w;
        return Rect{x, dpi.px(kTabY0), x + w - dpi.px(10), dpi.px(kTabY0) + dpi.px(kTabH)};
    }
    // Hit-test twin of tabRect: identical math, single implementation.
    int tabIndexAt(int x, int tabCount, bool student) const {
        int w = tabWidth(student);
        int rel = x - dpi.px(kTabX0);
        if (rel < 0 || w <= 0) return -1;
        int idx = rel / w;
        return (idx >= 0 && idx < tabCount) ? idx : -1;
    }
    Rect headerRect(int width) const { return Rect{0, 0, width, headerH()}; }
    Rect tabBarRect(int width) const { return Rect{0, headerH(), width, headerH() + tabBarH()}; }
    Rect contentRect(int width, int height) const {
        return Rect{0, contentTop(), width, height - statusH()};
    }
    Rect statusRect(int width, int height) const {
        return Rect{0, height - statusH(), width, height};
    }
    Rect logoutRect(int width) const {
        int w = dpi.px(kLogoutW);
        return Rect{width - w - dpi.px(20), dpi.px(10), width - dpi.px(20), dpi.px(44)};
    }
};

// ------------------------------------------------------- Min window ----

struct MinWindow {
    static constexpr int kMinW = 1024;
    static constexpr int kMinH = 640;
    static int minWidth(const Dpi& dpi) { return dpi.px(kMinW); }
    static int minHeight(const Dpi& dpi) { return dpi.px(kMinH); }
};

// ------------------------------------------------------- Button rows ---
// One helper builds N buttons in a row; render draws rects[i], hit-test
// checks the same rects[i]. Widths are explicit so labels never clip.

inline std::vector<Rect> buttonRow(int x0, int y, int h, const std::vector<int>& widths, int gap) {
    std::vector<Rect> out;
    out.reserve(widths.size());
    int x = x0;
    for (int w : widths) {
        int ww = (w > 0) ? w : 0;
        out.push_back(Rect{x, y, x + ww, y + h});
        x += ww + gap;
    }
    return out;
}

inline int hitButtonRow(const std::vector<Rect>& rects, int x, int y) {
    for (size_t i = 0; i < rects.size(); ++i) {
        if (rects[i].contains(x, y)) return static_cast<int>(i);
    }
    return -1;
}

// ------------------------------------------------------------- Tables --

struct TableGeometry {
    int tableY{0};
    int headerH{40};
    int rowH{36};
    size_t startIdx{0};
    size_t visibleCount{0};
    size_t totalCount{0};
    size_t pageSize{12};
    int pageIdx{0};

    int tableH() const {
        size_t rows = (visibleCount == 0) ? 1 : visibleCount;
        return headerH + static_cast<int>(rows) * rowH;
    }
    int rowY(size_t visibleRow) const { return tableY + headerH + static_cast<int>(visibleRow) * rowH; }
    Rect rowRect(size_t visibleRow, int width, int margin = 20) const {
        int y = rowY(visibleRow);
        return Rect{margin, y, width - margin, y + rowH};
    }
    // Right-aligned action buttons inside a row (Edit/Delete pattern).
    Rect actionRect(int width, int slot /*0 = inner, 1 = outer*/) const {
        // slot 0: {w-200, w-115}; slot 1: {w-105, w-25}, rowH-5 tall.
        int y0 = 0; // caller offsets by rowY
        if (slot == 0) return Rect{width - 200, y0 + 5, width - 115, y0 + rowH - 5};
        return Rect{width - 105, y0 + 5, width - 25, y0 + rowH - 5};
    }
    int pagerY() const { return tableY + tableH() + 12; }
};

inline TableGeometry pagedTable(int tableY, int headerH, int rowH, size_t totalCount,
                                size_t pageSize, int pageIdx) {
    TableGeometry g;
    g.tableY = tableY;
    g.headerH = headerH;
    g.rowH = rowH;
    g.totalCount = totalCount;
    g.pageSize = (pageSize == 0) ? 10 : pageSize;
    size_t pages = (totalCount + g.pageSize - 1) / g.pageSize;
    if (pages == 0) pages = 1;
    if (pageIdx >= static_cast<int>(pages)) pageIdx = static_cast<int>(pages) - 1;
    if (pageIdx < 0) pageIdx = 0;
    g.pageIdx = pageIdx;
    g.startIdx = static_cast<size_t>(pageIdx) * g.pageSize;
    size_t endIdx = (std::min)(g.startIdx + g.pageSize, totalCount);
    g.visibleCount = (endIdx > g.startIdx) ? (endIdx - g.startIdx) : 0;
    return g;
}

// ---------------------------------------------------------------- Grid --

struct GridSpec {
    int cols{2};
    int rowsPerPage{1};
    int tileW{0};
    int tileH{0};
    int thumbH{0};
    int labelH{44};
    int gap{8};
    size_t pageSize{0};
    size_t totalPages{1};
    int pageIdx{0};
};

inline GridSpec computeGrid(int availW, int availH, size_t total,
                            int tileTarget = 230, int minTile = 120,
                            int gap = 8, int maxCols = 8) {
    GridSpec g;
    g.gap = gap;
    int cols = (tileTarget > 0) ? (availW / tileTarget) : 2;
    if (cols < 2) cols = 2;
    if (cols > maxCols) cols = maxCols;
    g.cols = cols;
    int tileW = (availW - (cols - 1) * gap) / cols;
    if (tileW < minTile) tileW = minTile;
    g.tileW = tileW;
    int thumbH = ((tileW - 4) * 9) / 16;
    if (thumbH < 60) thumbH = 60;
    g.thumbH = thumbH;
    g.tileH = thumbH + 4 + g.labelH;
    int rows = (availH + gap) / (g.tileH + gap);
    if (rows < 1) rows = 1;
    g.rowsPerPage = rows;
    g.pageSize = static_cast<size_t>(cols) * static_cast<size_t>(rows);
    size_t pages = (total + g.pageSize - 1) / g.pageSize;
    if (pages == 0) pages = 1;
    g.totalPages = pages;
    return g;
}

inline int clampPage(int pageIdx, size_t total, size_t pageSize) {
    if (pageSize == 0) pageSize = 10;
    size_t pages = (total + pageSize - 1) / pageSize;
    if (pages == 0) pages = 1;
    if (pageIdx >= static_cast<int>(pages)) pageIdx = static_cast<int>(pages) - 1;
    if (pageIdx < 0) pageIdx = 0;
    return pageIdx;
}

inline Rect gridTileRect(int x0, int y0, int pos, const GridSpec& spec) {
    int r = pos / spec.cols;
    int c = pos % spec.cols;
    int x = x0 + c * (spec.tileW + spec.gap);
    int y = y0 + r * (spec.tileH + spec.gap);
    return Rect{x, y, x + spec.tileW, y + spec.tileH};
}

// --------------------------------------------------------------- Pager --

struct PagerRects {
    Rect prev{20, 0, 130, 32};
    Rect info{140, 0, 440, 32};
    Rect next{450, 0, 550, 32};
    int barY{0};
    bool visible{false};
};

inline PagerRects pagerGeometry(int tableY, int tableH, size_t totalCount, size_t pageSize) {
    PagerRects p;
    if (pageSize == 0) pageSize = 10;
    size_t pages = (totalCount + pageSize - 1) / pageSize;
    if (pages == 0) pages = 1;
    if (pages <= 1 || totalCount == 0) {
        p.visible = false;
        p.barY = -1;
        return p;
    }
    p.visible = true;
    p.barY = tableY + tableH + 12;
    p.prev = Rect{20, p.barY, 130, p.barY + 32};
    p.info = Rect{140, p.barY, 440, p.barY + 32};
    p.next = Rect{450, p.barY, 550, p.barY + 32};
    return p;
}

// Returns -1 (none), 0 (prev), 1 (next).
inline int hitPager(const PagerRects& p, int pageIdx, size_t totalCount, size_t pageSize, int x, int y) {
    if (!p.visible) return -1;
    if (pageSize == 0) pageSize = 10;
    size_t pages = (totalCount + pageSize - 1) / pageSize;
    if (pages <= 1) return -1;
    if (y < p.barY || y > p.barY + 32) return -1;
    if (p.prev.contains(x, y) && pageIdx > 0) return 0;
    if (p.next.contains(x, y) && pageIdx + 1 < static_cast<int>(pages)) return 1;
    return -1;
}

// --------------------------------------------------------------- Modal --

struct DialogPlacement {
    int x{0};
    int y{0};
    int w{500};
    int h{360};
};

inline DialogPlacement fitCenteredDialog(int reqW, int reqH, int areaW, int areaH) {
    DialogPlacement d;
    d.w = (reqW < areaW) ? reqW : areaW;
    if (d.w < 320) d.w = (areaW < 320) ? areaW : 320;
    d.h = (reqH < areaH) ? reqH : areaH;
    if (d.h < 200) d.h = (areaH < 200) ? areaH : 200;
    d.x = (areaW - d.w) / 2;
    if (d.x < 0) d.x = 0;
    d.y = (areaH - d.h) / 2;
    if (d.y < 0) d.y = 0;
    return d;
}

// ---------------------------------------------------------- Text codec --
// Correct UTF-8 <-> UTF-16 conversion (multi-byte aware). Portable so the
// codec itself is unit-testable on any platform.

inline std::wstring Utf8ToWide(const std::string& utf8) {
    std::wstring out;
    out.reserve(utf8.size());
    size_t i = 0;
    const size_t n = utf8.size();
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        uint32_t cp = 0;
        size_t extra = 0;
        if (c < 0x80) {
            cp = c;
            extra = 0;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            extra = 3;
        } else {
            // Stray continuation byte: preserve visibly, keep going.
            cp = 0xFFFD;
            extra = 0;
        }
        if (i + extra >= n) {
            // Truncated sequence at end of input.
            cp = 0xFFFD;
            extra = n - i - 1;
        } else {
            for (size_t k = 1; k <= extra; ++k) {
                unsigned char cc = static_cast<unsigned char>(utf8[i + k]);
                if ((cc & 0xC0) != 0x80) {
                    cp = 0xFFFD;
                    extra = k - 1;
                    break;
                }
                cp = (cp << 6) | (cc & 0x3F);
            }
        }
        // Reject overlongs / surrogates / out-of-range into replacement char.
        bool valid = true;
        if (extra == 1 && cp < 0x80) valid = false;
        else if (extra == 2 && cp < 0x800) valid = false;
        else if (extra == 3 && cp < 0x10000) valid = false;
        if ((cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) valid = false;
        if (!valid) cp = 0xFFFD;
        if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
        i += 1 + extra;
    }
    return out;
}

inline std::string WideToUtf8(const std::wstring& wide) {
    std::string out;
    out.reserve(wide.size());
    size_t i = 0;
    const size_t n = wide.size();
    auto push = [&out](uint32_t cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    while (i < n) {
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp <= 0xDBFF && i + 1 < n) {
            uint32_t lo = static_cast<uint32_t>(wide[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            } else {
                cp = 0xFFFD;
            }
        } else if (sizeof(wchar_t) == 2 && cp >= 0xDC00 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        push(cp);
        ++i;
    }
    return out;
}

// Shorten UTF-8 to at most maxBytes without splitting a code point.
// No ellipsis is added; callers that want a marker append their own.
inline std::string truncateUtf8(const std::string& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) {
        --cut; // back up over continuation bytes to a leader
    }
    // If the whole budget is continuation bytes (degenerate input), the
    // leader itself does not fit — return empty rather than half a char.
    if (cut == 0) return std::string{};
    return s.substr(0, cut);
}

// ------------------------------------------------------ Keyboard focus --

struct FocusItem {
    int id{0};
    Rect rect;
};

inline int focusNext(int current, int count) {
    if (count <= 0) return -1;
    if (current < 0) return 0;
    return (current + 1) % count;
}

inline int focusPrev(int current, int count) {
    if (count <= 0) return -1;
    if (current < 0) return count - 1;
    return (current - 1 + count) % count;
}

// Spatial navigation: nearest item center in the given direction.
// dir: 0=left, 1=right, 2=up, 3=down. Returns index or -1.
inline int focusSpatial(const std::vector<FocusItem>& items, int current, int dir) {
    if (items.empty() || current < 0 || current >= static_cast<int>(items.size())) return -1;
    auto center = [](const Rect& r) -> std::pair<int, int> {
        return {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    };
    auto [cx, cy] = center(items[current].rect);
    int best = -1;
    long long bestScore = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        if (static_cast<int>(i) == current) continue;
        auto [ix, iy] = center(items[i].rect);
        int dx = ix - cx;
        int dy = iy - cy;
        bool inDir = false;
        long long primary = 0, secondary = 0;
        switch (dir) {
        case 0: inDir = dx < 0; primary = -dx; secondary = (dy >= 0 ? dy : -dy); break;
        case 1: inDir = dx > 0; primary = dx; secondary = (dy >= 0 ? dy : -dy); break;
        case 2: inDir = dy < 0; primary = -dy; secondary = (dx >= 0 ? dx : -dx); break;
        default: inDir = dy > 0; primary = dy; secondary = (dx >= 0 ? dx : -dx); break;
        }
        if (!inDir || primary <= 0) continue;
        long long score = primary * 4 + secondary;
        if (best < 0 || score < bestScore) {
            best = static_cast<int>(i);
            bestScore = score;
        }
    }
    return best;
}

} // namespace kms::console::gui::layout
