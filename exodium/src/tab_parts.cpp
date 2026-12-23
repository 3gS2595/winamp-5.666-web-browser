#include "tab_parts.h"

#include <algorithm>

namespace exodium {

TabParts PlaceTabParts(const TabBox& tab, const TabFace& face) {
    const int width = tab.width();
    // How many of Claude's mark, the icon, the speaker and the close button there is room
    // for. There is always room for one: the narrowest tab is wider than an icon.
    const int room = std::clamp(width / kTabIconSlot, 1, 4);
    const bool hasClose = face.closeButton && (face.active || width >= kTabCloseMinWidth);

    // They are given room in this order: the close button first, the active tab's as in
    // Chrome, and another tab's because it only has one while there is room for it and
    // two things more; then Claude's mark, which says to leave the tab alone; then the
    // speaker, which says what the icon doesn't; then the icon.
    int left = room;
    const auto take = [&left](bool wanted) {
        if (!wanted || left == 0) return false;
        --left;
        return true;
    };
    const bool close = take(hasClose);
    const bool claude = take(face.claude);
    const bool speaker = take(face.speaker);
    const bool icon = take(face.icon);

    TabParts parts;
    const int top = tab.top + (tab.height() - kTabIconSize) / 2;
    const auto square = [top](int x) { return TabBox{x, top, x + kTabIconSize, top + kTabIconSize}; };

    // With room for nothing else, the close button goes in the middle and the title gives way.
    if (close && room == 1) {
        parts.close = square(tab.left + (width - kTabIconSize) / 2);
        parts.title = {tab.left, tab.top, tab.left, tab.bottom};
        return parts;
    }

    int right = tab.right;
    if (close) {
        parts.close = square(right - kTabIconPadding - kTabIconSize);
        right -= kTabIconSlot;
    }
    // The speaker goes at the right end, left of any close button, if that leaves room for
    // the icon's place at the left end as well. If not, it takes the icon's place, which
    // it then has to itself.
    const bool speakerRight = speaker && room >= (close ? 1 : 0) + (claude ? 1 : 0) + 2;
    if (speakerRight) {
        parts.speaker = square(right - kTabIconPadding - kTabIconSize);
        right -= kTabIconSlot;
    }
    int x = tab.left;
    if (claude) {
        parts.claude = square(x + kTabIconPadding);
        x += kTabIconSlot;
    }
    if (icon || (speaker && !speakerRight)) {
        (icon ? parts.icon : parts.speaker) = square(x + kTabIconPadding);
        x += kTabIconSlot;
    }
    parts.title = {x, tab.top, right - x >= kTabTitleMinWidth ? right : x, tab.bottom};
    return parts;
}

TabBox TabCloseBox(const TabBox& tab, bool closeButtons, bool active) {
    return PlaceTabParts(tab, {.closeButton = closeButtons, .active = active}).close;
}

} // namespace exodium
