#include "layouts.h"

#include "text_util.h"

#include <algorithm>
#include <optional>
#include <tuple>

namespace layouts {

namespace {

using exodium::ParseNumber;
using exodium::SplitColumns;

constexpr std::wstring_view kHeader = L"screen-layouts";
constexpr int kVersion = 1;
constexpr std::wstring_view kArrangedFor = L"arranged-for";
constexpr std::wstring_view kLayout = L"layout";
constexpr std::wstring_view kWindow = L"window";
constexpr std::wstring_view kDouble = L"double";
constexpr std::wstring_view kSingle = L"single";
constexpr std::size_t kMaxName = 200;

// How far a stretch from `from` to `to` moves to lie between `least` and `most`: not at all
// if it does, and with its start at `least` if it is too long to.
[[nodiscard]] LONG ShiftOnto(LONG from, LONG to, LONG least, LONG most) noexcept {
    if (to - from >= most - least || from < least) return least - from;
    if (to > most) return most - to;
    return 0;
}

// A window's place from its four columns, if they are numbers and it has a size.
[[nodiscard]] std::optional<RECT> PlaceIn(const std::vector<std::wstring_view>& columns, std::size_t first) {
    LONG edges[4];
    for (std::size_t i = 0; i < 4; ++i) {
        const std::optional<int> edge = ParseNumber<int>(columns[first + i]);
        if (!edge) return std::nullopt;
        edges[i] = *edge;
    }
    if (edges[2] <= edges[0] || edges[3] <= edges[1]) return std::nullopt;
    return RECT{edges[0], edges[1], edges[2], edges[3]};
}

} // namespace

std::wstring ScreensName(std::vector<RECT> monitors) {
    std::ranges::sort(monitors, {}, [](const RECT& monitor) { return std::tuple(monitor.left, monitor.top); });
    std::wstring name;
    for (const RECT& monitor : monitors) {
        if (!name.empty()) name += L' ';
        name.append(std::to_wstring(monitor.right - monitor.left)).append(1, L'x');
        name.append(std::to_wstring(monitor.bottom - monitor.top)).append(1, L'@');
        name.append(std::to_wstring(monitor.left)).append(1, L',').append(std::to_wstring(monitor.top));
    }
    return name;
}

std::wstring CleanName(std::wstring_view name) {
    return std::wstring(exodium::Trim(exodium::SingleLine(name, kMaxName)));
}

std::wstring SerializeLayouts(const Store& store) {
    std::wstring text;
    text.append(kHeader).append(1, L'\t').append(std::to_wstring(kVersion)).append(1, L'\n');
    text.append(kArrangedFor).append(1, L'\t').append(store.arrangedFor).append(1, L'\n');
    for (const auto& [screens, layout] : store.layouts) {
        text.append(kLayout).append(1, L'\t').append(screens).append(1, L'\t');
        text.append(layout.doubleSize ? kDouble : kSingle).append(1, L'\n');
        for (const auto& [name, place] : layout.places) {
            text.append(kWindow).append(1, L'\t').append(name);
            for (const LONG edge : {place.left, place.top, place.right, place.bottom}) {
                text.append(1, L'\t').append(std::to_wstring(edge));
            }
            text.append(1, L'\n');
        }
    }
    return text;
}

Store ParseLayouts(std::wstring_view text) {
    Store store;
    Layout* layout = nullptr; // the one the windows that follow belong to
    for (std::size_t start = 0; start < text.size();) {
        const std::size_t end = std::min(text.find(L'\n', start), text.size());
        const std::vector<std::wstring_view> columns = SplitColumns(text.substr(start, end - start));
        start = end + 1;
        if (columns.empty()) continue;
        if (columns[0] == kArrangedFor && columns.size() >= 2) {
            store.arrangedFor = CleanName(columns[1]);
        } else if (columns[0] == kLayout && columns.size() >= 3 && !CleanName(columns[1]).empty()) {
            layout = &store.layouts[CleanName(columns[1])];
            layout->doubleSize = columns[2] == kDouble;
        } else if (columns[0] == kWindow && columns.size() >= 6 && layout) {
            const std::wstring name = CleanName(columns[1]);
            const std::optional<RECT> place = PlaceIn(columns, 2);
            if (!name.empty() && place) layout->places[name] = *place;
        }
    }
    return store;
}

RECT FitOntoScreen(RECT place, bool sizable, const RECT& screen) {
    if (sizable) {
        place.right = std::min(place.right, place.left + (screen.right - screen.left));
        place.bottom = std::min(place.bottom, place.top + (screen.bottom - screen.top));
    }
    const LONG across = ShiftOnto(place.left, place.right, screen.left, screen.right);
    const LONG down = ShiftOnto(place.top, place.bottom, screen.top, screen.bottom);
    RECT fitted{place.left + across, place.top + down, place.right + across, place.bottom + down};
    // Not all of the screen: a window without a caption that covers a whole screen is taken for
    // a game or a video gone full screen, which AltSnap leaves alone and a taskbar that hides
    // itself doesn't come up over. Exodium's maximized windows leave a row out too.
    if (sizable && ::EqualRect(&fitted, &screen)) --fitted.bottom;
    return fitted;
}

} // namespace layouts
