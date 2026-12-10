#include "../../tests/test_framework.h"

#include "layouts.h"

#include <format>
#include <string>

using namespace layouts;

namespace {

// A place as text, so that two can be compared and a wrong one read.
std::wstring Text(const RECT& place) {
    return std::format(L"{},{} to {},{}", place.left, place.top, place.right, place.bottom);
}

constexpr RECT kSmallScreen{0, 0, 1920, 1080};

} // namespace

TEST_CASE(OneScreenIsNamedByItsSizeAndCorner) {
    EXPECT_EQ(ScreensName({{0, 0, 3072, 1728}}), std::wstring(L"3072x1728@0,0"));
    EXPECT_EQ(ScreensName({{0, 0, 1920, 1080}}), std::wstring(L"1920x1080@0,0"));
}

TEST_CASE(ScreensAreNamedFromTheLeftWhateverOrderTheyComeIn) {
    const std::wstring name = L"1920x1080@-1920,0 2560x1440@0,0";
    EXPECT_EQ(ScreensName({{0, 0, 2560, 1440}, {-1920, 0, 0, 1080}}), name);
    EXPECT_EQ(ScreensName({{-1920, 0, 0, 1080}, {0, 0, 2560, 1440}}), name);
}

TEST_CASE(NoScreensHaveNoName) {
    EXPECT_EQ(ScreensName({}), std::wstring());
}

TEST_CASE(LayoutsComeBackAsTheyWereWritten) {
    Store store;
    store.arrangedFor = L"1920x1080@0,0";
    Layout& large = store.layouts[L"3072x1728@0,0"];
    large.doubleSize = true;
    large.places[L"main"] = {2234, 196, 2784, 428};
    large.places[L"frame Winamp Library"] = {1400, 196, 2232, 834};
    Layout& small = store.layouts[L"1920x1080@0,0"];
    small.places[L"main"] = {-20, 40, 255, 156};

    const Store read = ParseLayouts(SerializeLayouts(store));
    EXPECT_EQ(read.arrangedFor, store.arrangedFor);
    EXPECT_EQ(read.layouts.size(), 2u);
    const Layout& readLarge = read.layouts.at(L"3072x1728@0,0");
    EXPECT(readLarge.doubleSize);
    EXPECT_EQ(readLarge.places.size(), 2u);
    EXPECT_EQ(Text(readLarge.places.at(L"main")), Text(large.places[L"main"]));
    EXPECT_EQ(Text(readLarge.places.at(L"frame Winamp Library")), Text(large.places[L"frame Winamp Library"]));
    const Layout& readSmall = read.layouts.at(L"1920x1080@0,0");
    EXPECT(!readSmall.doubleSize);
    EXPECT_EQ(Text(readSmall.places.at(L"main")), Text(small.places[L"main"]));
}

TEST_CASE(LinesThatMakeNoSenseArePassedOver) {
    const Store read = ParseLayouts(L"screen-layouts\t1\n"
                                    L"window\tmain\t1\t2\t3\t4\n" // before any layout
                                    L"something new\tin a later version\n"
                                    L"\n"
                                    L"layout\t1920x1080@0,0\tdouble\n"
                                    L"window\tmain\t10\t20\t285\t136\n"
                                    L"window\teq\t10\ttwenty\t285\t136\n" // not a number
                                    L"window\tpe\t10\t20\t10\t136\n"      // no width
                                    L"window\t\t10\t20\t285\t136\n"       // no name
                                    L"window\tvideo\t10\t20\n");          // too short
    EXPECT_EQ(read.layouts.size(), 1u);
    const Layout& layout = read.layouts.at(L"1920x1080@0,0");
    EXPECT(layout.doubleSize);
    EXPECT_EQ(layout.places.size(), 1u);
    EXPECT_EQ(Text(layout.places.at(L"main")), std::wstring(L"10,20 to 285,136"));
}

TEST_CASE(AnEmptyFileIsNoLayouts) {
    const Store read = ParseLayouts(L"");
    EXPECT(read.arrangedFor.empty());
    EXPECT(read.layouts.empty());
}

TEST_CASE(AWindowsNameIsKeptOnOneLine) {
    EXPECT_EQ(CleanName(L"  Waveform\tSeeker\r\n"), std::wstring(L"Waveform Seeker"));
    EXPECT_EQ(CleanName(L" \t "), std::wstring());
}

TEST_CASE(AWindowOnTheScreenStaysWhereItIs) {
    EXPECT_EQ(Text(FitOntoScreen({100, 50, 650, 282}, false, kSmallScreen)), std::wstring(L"100,50 to 650,282"));
    EXPECT_EQ(Text(FitOntoScreen({0, 0, 1920, 1000}, true, kSmallScreen)), std::wstring(L"0,0 to 1920,1000"));
}

TEST_CASE(AWindowOffTheScreenComesOntoItByTheLeast) {
    // Off the right, as Winamp's main window is at 1080p when it was arranged at 4K.
    EXPECT_EQ(Text(FitOntoScreen({2234, 196, 2784, 428}, false, kSmallScreen)), std::wstring(L"1370,196 to 1920,428"));
    // Off the bottom right.
    EXPECT_EQ(Text(FitOntoScreen({2088, 1533, 2638, 1765}, false, kSmallScreen)),
              std::wstring(L"1370,848 to 1920,1080"));
    // Off the top left.
    EXPECT_EQ(Text(FitOntoScreen({-40, -30, 235, 86}, false, kSmallScreen)), std::wstring(L"0,0 to 275,116"));
    // Hanging off one edge only: the other way it stays.
    EXPECT_EQ(Text(FitOntoScreen({1800, 500, 2075, 616}, false, kSmallScreen)), std::wstring(L"1645,500 to 1920,616"));
}

TEST_CASE(AScreenThatDoesNotStartAtZeroIsFittedOntoToo) {
    const RECT second{1920, 0, 4480, 1440};
    EXPECT_EQ(Text(FitOntoScreen({1800, 1400, 2075, 1516}, false, second)), std::wstring(L"1920,1324 to 2195,1440"));
}

TEST_CASE(ASizableWindowTooLargeIsMadeToFit) {
    EXPECT_EQ(Text(FitOntoScreen({700, 300, 2300, 1500}, true, kSmallScreen)), std::wstring(L"320,0 to 1920,1080"));
}

TEST_CASE(ASizableWindowNeverCoversAllOfTheScreen) {
    // Larger than the screen both ways, and one that was the screen's size to begin with.
    EXPECT_EQ(Text(FitOntoScreen({100, 100, 3100, 1800}, true, kSmallScreen)), std::wstring(L"0,0 to 1920,1079"));
    EXPECT_EQ(Text(FitOntoScreen({0, 0, 1920, 1080}, true, kSmallScreen)), std::wstring(L"0,0 to 1920,1079"));
}

TEST_CASE(AWindowTooLargeThatCannotBeSizedKeepsItsTopLeftOnTheScreen) {
    EXPECT_EQ(Text(FitOntoScreen({500, 300, 2700, 1500}, false, kSmallScreen)), std::wstring(L"0,0 to 2200,1200"));
}
