#include "test_framework.h"

#include "extensions_page.h"

#include <vector>

using namespace exodium;

TEST_CASE(ExtensionsPageShowsWhatIsInstalled) {
    const std::vector<ExtensionRow> extensions{
        {.id = "ddkjiahejlhfcafbddmgiahcphecmpfh",
         .name = L"uBlock Origin Lite",
         .version = L"2026.1218.1630",
         .picture = L"data:image/png;base64,AAAA",
         .on = true,
         .hasSettings = true,
         .next = L"2027.1",
         .asks = {L"Manage your downloads", L"Use \"x\""}},
        // An extension names itself, so its name is text and nothing else on the page.
        {.id = "nngceckbapebfimnlniiiahkandclblb", .name = L"</script><b>\"x\"", .version = L"1"},
    };
    const std::wstring rows = L"[[\"ddkjiahejlhfcafbddmgiahcphecmpfh\",\"uBlock Origin Lite\",\"2026.1218.1630\","
                              L"\"data:image/png;base64,AAAA\",true,true,\"2027.1\",[\"Manage your downloads\",\"Use \\\"x\\\"\",]],\n"
                              L"[\"nngceckbapebfimnlniiiahkandclblb\",\"\\u003c/script>\\u003cb>\\\"x\\\"\",\"1\",\"\",false,false,\"\",[]],\n]";

    const std::wstring html = BuildExtensionsPageHtml(extensions, L"It wasn't </script> added");
    EXPECT(html.starts_with(L"<!doctype html>"));
    EXPECT(html.contains(L"let extensions = " + rows + L";"));
    EXPECT(html.contains(L"const notice = \"It wasn't \\u003c/script> added\";"));
    EXPECT(html.ends_with(L"</script></body></html>"));
    // A page that is open is told the same way.
    EXPECT_EQ(ExtensionsPageUpdate(extensions), L"show(" + rows + L")");
    EXPECT_EQ(ExtensionsPageUpdate({}), std::wstring(L"show([])"));

    // What it sends back is what extensions_ui.cpp listens for.
    for (const std::wstring_view what : {kExtensionsPageUp, kExtensionsPageSettings, kExtensionsPageRemove,
                                         kExtensionsPageAllow}) {
        EXPECT(html.contains(L"say('" + std::wstring(what) + L"', "));
    }
    EXPECT(html.contains(L"say(box.checked ? '" + std::wstring(kExtensionsPageOn) + L"' : '" +
                         std::wstring(kExtensionsPageOff) + L"', id)"));
}
