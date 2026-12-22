// The browser extensions in the user's profile: any number of them, fetched from the Chrome
// Web Store and kept up to date from there, and a little one of Exodium's own that tells an
// extension's popup which tab it is for (extension_popup.cpp). Claude's tabs have a profile
// of their own with no extensions in it (webview.cpp), so none ever reaches a page of
// Claude's. What is installed is shown, and turned on and off and removed, on a page of
// Exodium's own (extensions_ui.cpp).
//
// Each has a folder named by its id in Plugins\exodium_data\extensions, and what is
// installed is what has a folder there. WebView2 keeps the extensions a profile has been
// given, whether each is on, and its data, and loads each again from its folder whenever the
// browser process starts. The folder is always the same one, so the data (such as
// Bitwarden's account and vault) stays with an extension from one version to the next. A
// newer version is fetched and checked in the background and set aside beside it, and put in
// its place the next time Winamp starts, before the browser process does: its files can't be
// changed under an extension that is running. Only the very first version goes in at once,
// as nothing is using its folder yet.
//
// Loading the folder again isn't enough for a new version, though: WebView2 reads its new
// manifest but goes on running the background script of the version it was given, from its
// cache. Bitwarden 2026.10.2's script asked for files 2026.11.0 no longer had, and failed
// at everything until the folder was given to the profile again, which keeps its data. So
// each folder is given once more when it is new, and marked when it has been.
//
// One that goes from the profile while Exodium runs was removed there, with the store's own
// "Remove from Chrome", and its folder goes too. One the profile hasn't got to begin with is
// given to it again: the profile may be a new one, or WebView2 may have failed to load it.
//
// The store's packages are signed, and nothing is unpacked unless the signature made with
// the extension's own key checks out (extension_package.h).
#include "browser.h"

#include "extension_manifest.h"
#include "extension_package.h"
#include "gdiplus_headers.h"
#include "text_util.h"

#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <system_error>

namespace exodium {

namespace {

using Microsoft::WRL::Callback;

// How long after start-up the store is first asked for newer versions, so as not to slow
// Winamp's start, and how often after that.
constexpr DWORD kFirstLookMs = 60 * 1000;
constexpr DWORD kLookEveryMs = 24 * 60 * 60 * 1000;
// A failed look is tried again sooner than a day.
constexpr DWORD kRetryMs = 60 * 60 * 1000;
constexpr std::size_t kMostAnswerBytes = 1 << 20;
constexpr std::size_t kMostPackageBytes = 256u << 20;
constexpr int kDownloadTries = 3;
// The size of an extension's picture on the extensions page, twice what it is shown at.
constexpr int kPagePictureSize = 64;

// Beside an extension's folder, named as it is with one of these after it.
constexpr wchar_t kStaged[] = L".new";          // the next version, until Winamp starts again
constexpr wchar_t kUnpacking[] = L".unpacking"; // the next version, while it is unpacked
constexpr wchar_t kOld[] = L".old";             // the last version, while the next takes its place
constexpr wchar_t kTabHelperFolder[] = L"exodium_tab_helper";
// In an extension's folder once the profile has been given it. A folder with new files comes
// without it: an extension's, whether its first version or one put in place of the last, and
// the helper's, whenever the plugin writes it anew.
constexpr wchar_t kGivenMark[] = L"exodium-given.txt";
// In the folder of a next version that asks to be allowed more than the one in use: once the
// user has been told, and once they have allowed it, which names the version they did.
constexpr wchar_t kToldMark[] = L"exodium-told.txt";
constexpr wchar_t kAllowedMark[] = L"exodium-allowed.txt";

// ---- Exodium's own extension ----

// Its key gives it the same id on every PC: kTabHelperId. Nothing is signed with it, so
// there is no private half to keep.
constexpr std::string_view kTabHelperManifest = R"({
   "manifest_version": 3,
   "name": "Exodium tab helper",
   "description": "Tells an extension's popup in Exodium which tab it is for.",
   "version": "1.0",
   "permissions": [ "debugger" ],
   "key": "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAqByt52TM09PhFLYEoTtPPzRfXyeROFIUVVOuXDNh39Z+dqpkNv+q+bfmrYRpUrNEBGmcgyWJbiJ5UcK9zQvyMhNzNLVh1u9eK6GeUv6QD9UsXOqsOHochyMmyf+vX77mKyz0oHqdkyMdmcCqD8Soih42GjOYcjZNb01MHgUt+K9Y13ZwGAX/NlAl022vTxPYBn9iV5pcFldWrTFwH9PJ4Em47KCvm+H5qftVPiRyS1UMr1O44hzxNac2yEH3Fo9tM4GY01hP5v9GvhCyQou6h7CEidaZjoNnNKFUoo9Svq6pqornxMNVi5hpnheexQeP6qKMTQQVk3Eq2jpIisI+twIDAQAB"
}
)";
// Opened in an extension's popup first, with the DevTools target id of the tab after the '#'.
// The debugger permission is for getTargets alone, which attaches to nothing: it is the one
// thing that gives the id an extension's tabs API knows a tab by from the id DevTools does.
constexpr std::string_view kTabHelperPage =
    "<!doctype html><meta charset=\"utf-8\"><title>Exodium</title>"
    "<body style=\"background:#101010\"></body><script src=\"tab.js\"></script>\n";
constexpr std::string_view kTabHelperScript = R"(// Says which of the browser's tabs Exodium's tab is: the one with the DevTools target id
// after the '#'.
const target = decodeURIComponent(location.hash.slice(1));
chrome.debugger.getTargets(targets => {
  const tab = targets.find(candidate => candidate.id === target);
  chrome.webview.postMessage({ tabId: tab && typeof tab.tabId === "number" ? tab.tabId : null });
});
)";

// ---- Exodium's fix for chrome.windows, in an extension's folder ----
//
// Extensions open windows of their own with chrome.windows.create, as Bitwarden does for a
// passkey, for unlocking and for an item popped out, and close them with
// chrome.windows.remove. In WebView2 the first hands back nothing for the window it opened,
// and Bitwarden's passkey window, which needs its id, never gets its request. The second
// drops the window's page but leaves the window open with nothing in it, as WebView2 tells
// the browser nothing (both measured on runtime 158). This script, run before the extension's
// own in its service worker, makes both do what they do in Chrome, with the same calls the
// extension can make itself: it reads nothing of what the extension keeps, keeps nothing, and
// talks to nothing outside it. The extension's own files stay as they came; the manifest names
// a little script of Exodium's as the service worker, which runs this and then the extension's.
constexpr std::string_view kWindowsFixName = "exodium_windows.js";
constexpr std::string_view kWorkerName = "exodium_background.js";
constexpr std::string_view kWindowsFixScript = R"js(// Exodium (exodium\src\extensions.cpp): chrome.windows as Chrome has it, where WebView2
// falls short. Run before the extension's own service worker.
(() => {
  const windows = globalThis.chrome && chrome.windows;
  if (!windows || typeof windows.create !== "function" || typeof windows.remove !== "function") return;
  const create = windows.create.bind(windows);
  const remove = windows.remove.bind(windows);
  const own = chrome.runtime.getURL("");
  const closer = chrome.runtime.getURL("exodium_close.html");
  const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
  // Chrome's way: the callback if one is given, a promise if not.
  const either = (promise, callback) => {
    if (typeof callback !== "function") return promise;
    promise.then(callback, () => callback(undefined));
  };
  // An address up to its '#': the page, whichever of its routes it has gone on to since.
  const pageOf = url => String(url ?? "").split("#")[0];

  // WebView2 opens the window but hands back nothing. It is the one there afterwards that
  // wasn't before, with the page it was asked for in it. If none turns up, nothing it is.
  const madeFor = async (options, before) => {
    const asked = [].concat(options?.url ?? []).map(url => pageOf(new URL(url, own).href));
    if (!asked.length) return undefined;
    for (let tries = 0; tries < 50; tries++) {
      const found = (await windows.getAll({ populate: true })).find(
        w => !before.has(w.id) && (w.tabs ?? []).some(t => asked.includes(pageOf(t.url || t.pendingUrl))));
      if (found) return found;
      await pause(100);
    }
    return undefined;
  };
  windows.create = (options, callback) =>
    either((async () => {
      const before = await windows.getAll().then(all => new Set(all.map(w => w.id)), () => null);
      const made = await create(options);
      if (made || !before) return made;
      return madeFor(options, before).catch(() => undefined);
    })(), callback);

  // Removing a window of the extension's own drops its page but leaves the window open, with
  // nothing in it. Its page goes to one that closes its own window instead, which the browser
  // hears of as from any page. Any other window is removed as asked, and so is this one if it
  // hasn't gone in 3 seconds.
  windows.remove = (windowId, callback) =>
    either((async () => {
      const win = await windows.get(windowId, { populate: true }).catch(() => undefined);
      const tab = win?.tabs?.length === 1 ? win.tabs[0] : undefined;
      if (!tab?.url?.startsWith(own)) return remove(windowId);
      const gone = new Promise(resolve => {
        const heard = id => { if (id === windowId) done(true); };
        const timer = setTimeout(() => done(false), 3000);
        function done(went) {
          windows.onRemoved.removeListener(heard);
          clearTimeout(timer);
          resolve(went);
        }
        windows.onRemoved.addListener(heard);
      });
      await chrome.tabs.update(tab.id, { url: closer });
      if (!(await gone)) await remove(windowId);
    })(), callback);
})();
)js";
// The page the fix sends a window it removes to. Not one a web page can open: it isn't among
// the extension's web-accessible resources.
constexpr std::string_view kCloserPageName = "exodium_close.html";
constexpr std::string_view kCloserPage = "<!doctype html><meta charset=\"utf-8\"><title>Exodium</title>"
                                         "<body style=\"background:#101010\"></body><script src=\"exodium_close.js\"></script>\n";
constexpr std::string_view kCloserScriptName = "exodium_close.js";
constexpr std::string_view kCloserScript = "window.close();\n";

[[nodiscard]] std::filesystem::path ExtensionsDir() {
    std::error_code ignored;
    const std::filesystem::path dir = DataDir() / L"extensions";
    std::filesystem::create_directories(dir, ignored);
    return dir;
}

[[nodiscard]] std::string ReadSmallFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

[[nodiscard]] std::optional<std::string> VersionIn(const std::filesystem::path& folder) {
    return ManifestVersion(ReadSmallFile(folder / L"manifest.json"));
}

[[nodiscard]] bool GivenToProfile(const std::filesystem::path& folder) {
    std::error_code ignored;
    return std::filesystem::exists(folder / kGivenMark, ignored);
}

// The folder's files have changed: it is to be given to the profile again.
void TakeGivenMarkFrom(const std::filesystem::path& folder) {
    std::error_code ignored;
    std::filesystem::remove(folder / kGivenMark, ignored);
}

// Writes `contents` to the file unless it holds them already: whether it changed. Written
// beside it first and put in its place, so a crash halfway leaves the old file whole.
bool WriteIfDifferent(const std::filesystem::path& path, std::string_view contents) {
    if (ReadSmallFile(path) == contents) return false;
    std::filesystem::path writing = path;
    writing += L".writing";
    {
        std::ofstream out(writing, std::ios::binary | std::ios::trunc);
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.close();
        if (out.fail()) return false;
    }
    std::error_code error;
    std::filesystem::rename(writing, path, error);
    return !error;
}

// Writes the helper's files where they differ from what is there, as after an update of the
// plugin, and has the folder given to the profile again if any did.
void WriteTabHelper() {
    const std::filesystem::path folder = ExtensionsDir() / kTabHelperFolder;
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    bool changed = false;
    for (const auto& [name, contents] : {std::pair{L"manifest.json", kTabHelperManifest},
                                         std::pair{L"tab.html", kTabHelperPage},
                                         std::pair{L"tab.js", kTabHelperScript}}) {
        changed |= WriteIfDifferent(folder / name, contents);
    }
    if (changed) TakeGivenMarkFrom(folder);
}

// Puts the fix for chrome.windows in an extension's folder, its service worker running it
// first, and has the folder given to the profile again if that changed anything. Only for a
// service worker at the folder's top, beside which the one that runs it goes: an extension's
// finds the rest of its scripts from where its service worker is.
void PutWindowsFixIn(const std::filesystem::path& folder) {
    const std::filesystem::path manifestPath = folder / L"manifest.json";
    const std::string manifest = ReadSmallFile(manifestPath);
    const std::optional<ServiceWorker> worker = ManifestServiceWorker(manifest);
    if (!worker || worker->script.contains('/')) return;
    // Each file as it is to be: whether any had to be written, and whether all now are.
    bool changed = false, allThere = true;
    const auto put = [&](std::string_view name, std::string_view contents) {
        const std::filesystem::path path = folder / FromUtf8(name);
        changed |= WriteIfDifferent(path, contents);
        allThere = allThere && ReadSmallFile(path) == contents;
    };
    put(kWindowsFixName, kWindowsFixScript);
    put(kCloserPageName, kCloserPage);
    put(kCloserScriptName, kCloserScript);
    if (worker->script != kWorkerName) {
        put(kWorkerName, ServiceWorkerRunning(kWindowsFixName, *worker));
        // The manifest last, and only once all it is to run is there: a service worker that
        // can't load its scripts would leave the extension with no background at all.
        const std::optional<std::string> pointed = WithServiceWorker(manifest, kWorkerName);
        if (pointed && allThere) changed |= WriteIfDifferent(manifestPath, *pointed);
    }
    if (changed) TakeGivenMarkFrom(folder);
}

[[nodiscard]] std::filesystem::path FolderOf(const std::filesystem::path& dir, std::string_view id,
                                             std::wstring_view after = {}) {
    return dir / FromUtf8(id).append(after);
}

// What the folders in `dir` are named, one by one.
[[nodiscard]] std::vector<std::string> FolderNames(const std::filesystem::path& dir) {
    std::vector<std::string> names;
    std::error_code error;
    for (std::filesystem::directory_iterator at(dir, error), end; !error && at != end; at.increment(error)) {
        names.push_back(ToUtf8(at->path().filename().native()));
    }
    return names;
}

// The ids of the extensions that are installed: those with a folder, and a manifest in it.
[[nodiscard]] std::vector<std::string> InstalledIds(const std::filesystem::path& dir) {
    std::vector<std::string> ids = FolderNames(dir);
    std::erase_if(ids, [&dir](const std::string& id) { return !IsExtensionId(id) || !VersionIn(FolderOf(dir, id)); });
    return ids;
}

// Takes an extension's files away, and a version of it that was waiting. The manifest goes
// first: some of the files may be in use still, and without it what is left isn't an
// extension any more, and goes when Winamp next starts.
void RemoveFolder(const std::filesystem::path& dir, std::string_view id) {
    std::error_code ignored;
    std::filesystem::remove(FolderOf(dir, id) / L"manifest.json", ignored);
    std::filesystem::remove_all(FolderOf(dir, id), ignored);
    std::filesystem::remove_all(FolderOf(dir, id, kStaged), ignored);
}

// What the next version of an extension asks to be allowed that the one in use isn't, and the
// user hasn't allowed yet.
[[nodiscard]] std::vector<std::wstring> NextVersionAsks(const std::filesystem::path& dir, std::string_view id) {
    const std::filesystem::path staged = FolderOf(dir, id, kStaged);
    const std::optional<std::string> next = VersionIn(staged);
    if (!next || ReadSmallFile(staged / kAllowedMark) == *next) return {};
    return NewlyAsked(ReadSmallFile(FolderOf(dir, id) / L"manifest.json"), ReadSmallFile(staged / L"manifest.json"));
}

// The version of an extension fetched last time takes the place of the one in use, unless it
// has yet to be allowed what it asks for, and anything left half done goes. Run before the
// browser process starts, which would be using the folder.
void PutStagedVersionInPlace(const std::filesystem::path& dir, std::string_view id) {
    const std::filesystem::path current = FolderOf(dir, id), staged = FolderOf(dir, id, kStaged),
                                old = FolderOf(dir, id, kOld);
    std::error_code error;
    std::filesystem::remove_all(FolderOf(dir, id, kUnpacking), error);
    // Winamp went between the two renames below, last time.
    if (!std::filesystem::exists(current, error)) std::filesystem::rename(old, current, error);
    if (!std::filesystem::exists(current, error) && VersionIn(old)) return; // something has it open; next time
    std::filesystem::remove_all(old, error);
    if (!VersionIn(current)) {
        RemoveFolder(dir, id); // it was removed, and some of its files were in use then
        return;
    }
    if (!VersionIn(staged) || !NextVersionAsks(dir, id).empty()) return;
    error.clear();
    std::filesystem::rename(current, old, error);
    if (error) return; // something has it open; next time
    std::filesystem::rename(staged, current, error);
    if (error) {
        std::error_code ignored;
        std::filesystem::rename(old, current, ignored);
        return;
    }
    std::filesystem::remove_all(old, error);
}

void PutStagedVersionsInPlace() {
    const std::filesystem::path dir = ExtensionsDir();
    std::set<std::string> ids; // once each: an extension can have more than one folder here
    for (const std::string& name : FolderNames(dir)) {
        if (std::string id = name.substr(0, name.find('.')); IsExtensionId(id)) ids.insert(std::move(id));
    }
    for (const std::string& id : ids) PutStagedVersionInPlace(dir, id);
}

// ---- fetching, on a thread of its own ----

// The message the thread posts to Winamp's main window once it has fetched what it was asked
// for, or couldn't, and once it has looked for newer versions.
UINT FetchedMessage() {
    static const UINT message = ::RegisterWindowMessageW(L"Exodium.ExtensionFetched");
    return message;
}

enum class Look {
    Done,
    Failed,
    Theme, // it is no extension
};

struct Fetcher {
    HANDLE thread = nullptr;
    HANDLE stop = nullptr;           // set as Winamp exits
    HANDLE asked = nullptr;          // set when something is added to `wanted`
    std::mutex mutex;                // for the three below
    HINTERNET request = nullptr;     // which the UI thread closes to cut a download short
    std::vector<std::string> wanted; // the ids of extensions to install
    std::vector<std::pair<std::string, Look>> failed; // and of those that couldn't be, with why
    std::filesystem::path dir;       // ExtensionsDir(), worked out on the UI thread
    HWND winamp = nullptr;
};
Fetcher g_fetcher;

struct InternetHandle {
    HINTERNET handle = nullptr;
    ~InternetHandle() {
        if (handle) ::WinHttpCloseHandle(handle);
    }
};

// What an https address answers, if it answers 200 with no more than `most` bytes.
[[nodiscard]] std::optional<Bytes> HttpsGet(const std::wstring& url, std::size_t most) {
    URL_COMPONENTS parts{.dwStructSize = sizeof(parts)};
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) return std::nullopt;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) +
                              std::wstring(parts.lpszExtraInfo ? parts.lpszExtraInfo : L"", parts.dwExtraInfoLength);

    InternetHandle session{::WinHttpOpen(L"Exodium", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                         WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle) return std::nullopt;
    ::WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 60000);
    InternetHandle connection{::WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0)};
    if (!connection.handle) return std::nullopt;
    InternetHandle request{::WinHttpOpenRequest(connection.handle, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request.handle) return std::nullopt;
    {
        const std::scoped_lock lock(g_fetcher.mutex);
        if (::WaitForSingleObject(g_fetcher.stop, 0) == WAIT_OBJECT_0) return std::nullopt;
        g_fetcher.request = request.handle;
    }
    std::optional<Bytes> body;
    DWORD status = 0, size = sizeof(status);
    if (::WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        ::WinHttpReceiveResponse(request.handle, nullptr) &&
        ::WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) &&
        status == 200) {
        Bytes bytes;
        std::uint8_t buffer[64 * 1024];
        for (;;) {
            DWORD read = 0;
            if (!::WinHttpReadData(request.handle, buffer, sizeof(buffer), &read)) break;
            if (read == 0) {
                body = std::move(bytes);
                break;
            }
            if (bytes.size() + read > most) break;
            bytes.insert(bytes.end(), buffer, buffer + read);
        }
    }
    const std::scoped_lock lock(g_fetcher.mutex);
    // StopExtensions closed it already, to cut it short.
    if (g_fetcher.request != request.handle) request.handle = nullptr;
    g_fetcher.request = nullptr;
    return body;
}

[[nodiscard]] bool Stopping() noexcept {
    return ::WaitForSingleObject(g_fetcher.stop, 0) == WAIT_OBJECT_0;
}

// Asks the store for an extension's latest version, and fetches and unpacks it if it is
// newer than the one in use and the one waiting, or if there is none yet.
Look LookForNewVersion(const std::string& id) {
    const std::filesystem::path& dir = g_fetcher.dir;
    const std::filesystem::path folder = FolderOf(dir, id), stagedFolder = FolderOf(dir, id, kStaged);
    const std::optional<std::string> current = VersionIn(folder);
    const std::optional<std::string> staged = VersionIn(stagedFolder);

    CoTaskMemString browserVersion;
    {
        LPWSTR version = nullptr;
        if (SUCCEEDED(::GetAvailableCoreWebView2BrowserVersionString(nullptr, &version))) browserVersion.reset(version);
    }
    const auto answer = HttpsGet(StoreUpdateCheckUrl(id, browserVersion ? browserVersion.get() : L"0"), kMostAnswerBytes);
    if (!answer) return Look::Failed;
    const auto release =
        ParseStoreUpdateCheck(std::string_view(reinterpret_cast<const char*>(answer->data()), answer->size()), id);
    if (!release) return Look::Failed;
    const std::string& have = staged && (!current || CompareVersions(*staged, *current) > 0) ? *staged : current.value_or("");
    if (!have.empty() && CompareVersions(release->version, have) <= 0) return Look::Done;

    std::optional<Bytes> package;
    for (int attempt = 0; attempt < kDownloadTries && !package && !Stopping(); ++attempt) {
        package = HttpsGet(FromUtf8(release->codebase), kMostPackageBytes);
    }
    if (!package) return Look::Failed;
    if (!release->sha256Hex.empty()) {
        const auto said = HexDecode(release->sha256Hex);
        const auto hash = Sha256({ByteSpan(*package)});
        if (!said || !hash || !std::equal(said->begin(), said->end(), hash->begin(), hash->end())) return Look::Failed;
    }

    const std::filesystem::path unpacking = FolderOf(dir, id, kUnpacking);
    std::error_code error;
    std::filesystem::remove_all(unpacking, error);
    if (!UnpackStoreExtension(*package, id, unpacking)) return Look::Failed;
    // The store has the same button on a theme. The browser process dies of being given one.
    const auto manifest = ReadExtensionManifest(ReadSmallFile(unpacking / L"manifest.json"), kPagePictureSize);
    if (!manifest || manifest->isTheme) {
        std::filesystem::remove_all(unpacking, error);
        return manifest ? Look::Theme : Look::Failed;
    }
    PutWindowsFixIn(unpacking);
    if (Stopping()) return Look::Done; // cleared away as Winamp next starts, and fetched again then

    if (!current) {
        // The first: nothing is using its folder yet, so it goes in at once. What an earlier
        // removing left of it goes first.
        std::filesystem::remove_all(folder, error);
        std::filesystem::rename(unpacking, folder, error);
        return error ? Look::Failed : Look::Done;
    }
    if (!VersionIn(folder)) { // it was removed meanwhile
        std::filesystem::remove_all(unpacking, error);
        return Look::Done;
    }
    std::filesystem::remove_all(stagedFolder, error);
    std::filesystem::rename(unpacking, stagedFolder, error);
    return error ? Look::Failed : Look::Done;
}

// Holds a reference to the plugin's DLL for as long as it runs, so that Winamp can't unload
// it from under the thread if it is still busy as Winamp exits.
DWORD WINAPI FetchThread(void* module) {
    const HANDLE events[] = {g_fetcher.stop, g_fetcher.asked};
    DWORD wait = kFirstLookMs;
    for (;;) {
        const DWORD woke = ::WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, wait);
        if (woke == WAIT_OBJECT_0 + 1) {
            std::vector<std::string> wanted;
            {
                const std::scoped_lock lock(g_fetcher.mutex);
                wanted.swap(g_fetcher.wanted);
            }
            for (const std::string& id : wanted) {
                if (Stopping()) break;
                if (const Look look = LookForNewVersion(id); look != Look::Done) {
                    LogLine(L"The extension " + FromUtf8(id) + L" couldn't be fetched, or is a theme.");
                    const std::scoped_lock lock(g_fetcher.mutex);
                    g_fetcher.failed.emplace_back(id, look);
                }
                ::PostMessageW(g_fetcher.winamp, FetchedMessage(), 0, 0);
            }
        } else if (woke == WAIT_TIMEOUT) {
            wait = kLookEveryMs;
            for (const std::string& id : InstalledIds(g_fetcher.dir)) {
                if (!Stopping() && LookForNewVersion(id) == Look::Failed) wait = kRetryMs;
            }
            ::PostMessageW(g_fetcher.winamp, FetchedMessage(), 0, 0); // one may be waiting for the user now
        } else {
            break; // Winamp is exiting
        }
    }
    ::FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
}

void StartFetching() {
    if (g_fetcher.thread) return;
    g_fetcher.dir = ExtensionsDir();
    g_fetcher.winamp = g_app.winamp;
    if (!g_fetcher.stop) g_fetcher.stop = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_fetcher.asked) g_fetcher.asked = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HMODULE module = nullptr;
    if (!g_fetcher.stop || !g_fetcher.asked ||
        !::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&FetchThread), &module)) {
        return;
    }
    g_fetcher.thread = ::CreateThread(nullptr, 0, FetchThread, module, 0, nullptr);
    if (!g_fetcher.thread) ::FreeLibrary(module);
}

// ---- what is installed ----

// An extension's name, out of its texts in the user's language, or else in its own first one.
[[nodiscard]] std::wstring NameIn(const std::filesystem::path& folder, const ExtensionManifest& manifest) {
    const auto message = ManifestMessage(manifest.name);
    if (!message) return manifest.name;
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
    ::GetUserDefaultLocaleName(locale, static_cast<int>(std::size(locale)));
    std::wstring full = locale;
    std::ranges::replace(full, L'-', L'_'); // "en_GB", as the folders are named
    for (const std::wstring& name : {full, full.substr(0, full.find(L'_')), manifest.defaultLocale}) {
        const auto path = SafeArchivePath(ToUtf8(name));
        if (!path) continue;
        const std::string messages = ReadSmallFile(folder / L"_locales" / *path / L"messages.json");
        if (auto text = LocaleMessage(messages, *message); text && !text->empty()) return *text;
    }
    return manifest.name;
}

// A picture of an extension's, at the size of its toolbar button's. Read into memory first,
// so that the file isn't held open.
[[nodiscard]] UniqueIcon LoadIcon(const std::filesystem::path& folder, std::wstring_view picture) {
    const auto path = SafeArchivePath(ToUtf8(picture));
    if (!path) return {};
    const std::string png = ReadSmallFile(folder / *path);
    if (png.empty()) return {};
    ComPtr<IStream> stream;
    stream.Attach(::SHCreateMemStream(reinterpret_cast<const BYTE*>(png.data()), static_cast<UINT>(png.size())));
    if (!stream) return {};
    Gdiplus::Bitmap source(stream.Get());
    if (source.GetLastStatus() != Gdiplus::Ok) return {};
    Gdiplus::Bitmap sized(kExtensionIconSize, kExtensionIconSize, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics graphics(&sized);
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        graphics.DrawImage(&source, 0, 0, kExtensionIconSize, kExtensionIconSize);
    }
    HICON icon = nullptr;
    if (sized.GetHICON(&icon) != Gdiplus::Ok) return {};
    return UniqueIcon(icon);
}

// A picture of an extension's as an address a page can show it from.
[[nodiscard]] std::wstring PictureAddress(const std::filesystem::path& folder, std::wstring_view picture) {
    const auto path = SafeArchivePath(ToUtf8(picture));
    const std::string file = path ? ReadSmallFile(folder / *path) : std::string();
    if (file.empty()) return {};
    return L"data:image/png;base64," +
           FromUtf8(Base64Encode({reinterpret_cast<const std::uint8_t*>(file.data()), file.size()}));
}

// Makes the list of what is installed again from the folders. What the profile has said of
// each is kept.
void ListInstalled() {
    const std::filesystem::path dir = ExtensionsDir();
    std::vector<InstalledExtension> installed;
    for (const std::string& id : InstalledIds(dir)) {
        const std::filesystem::path folder = FolderOf(dir, id);
        const std::string text = ReadSmallFile(folder / L"manifest.json");
        // Drawn from twice the size it is shown at, which stays sharp on a screen at 200%.
        const auto manifest = ReadExtensionManifest(text, 2 * kExtensionIconSize);
        const auto forPage = ReadExtensionManifest(text, kPagePictureSize);
        if (!manifest || !forPage) continue;
        const InstalledExtension* const known = FindExtension(id);
        installed.push_back({.id = id,
                             .name = NameIn(folder, *manifest),
                             .version = manifest->version,
                             .popup = manifest->popup,
                             .optionsPage = manifest->optionsPage,
                             .icon = LoadIcon(folder, manifest->icon),
                             .picture = PictureAddress(folder, forPage->icon),
                             .next = FromUtf8(VersionIn(FolderOf(dir, id, kStaged)).value_or("")),
                             .asks = NextVersionAsks(dir, id),
                             .handle = known ? known->handle : nullptr});
    }
    std::ranges::sort(installed, {}, [](const InstalledExtension& extension) { return ToLower(extension.name); });
    g_app.extensions.installed = std::move(installed);
}

// ---- the extensions in the profile ----

[[nodiscard]] ComPtr<ICoreWebView2Profile7> ProfileOf(ICoreWebView2* webview) {
    ComPtr<ICoreWebView2_13> webview13;
    ComPtr<ICoreWebView2Profile> profile;
    ComPtr<ICoreWebView2Profile7> profile7;
    if (webview && SUCCEEDED(webview->QueryInterface(IID_PPV_ARGS(&webview13))) &&
        SUCCEEDED(webview13->get_Profile(&profile)) && profile) {
        profile.As(&profile7);
    }
    return profile7;
}

// What is installed, or what of it is on, has changed.
void ExtensionsChanged() {
    FollowBitwarden();
    RefreshExtensionButtons();
    RefreshExtensionsPages();
}

// Has the user told something, at the top of the extensions page.
void Tell(std::wstring_view notice) {
    LogLine(notice);
    g_app.extensionsNotice = notice;
    OpenForUser(kExtensionsUrl);
}

std::set<std::string> g_adding; // the ids of the extensions the user has asked for and that aren't in the profile yet

// The profile didn't take one: one that was only just asked for goes again, and the user is told.
void OnNotTaken(const std::string& id) {
    const InstalledExtension* const extension = FindExtension(id);
    if (g_adding.erase(id) == 0 || !extension) return;
    const std::wstring name = extension->name;
    RemoveFolder(ExtensionsDir(), id);
    ListInstalled();
    ExtensionsChanged();
    Tell(name + L" wasn't added: it doesn't run in Exodium.");
}

[[nodiscard]] bool IsOn(ICoreWebView2BrowserExtension* extension) noexcept {
    BOOL enabled = FALSE;
    return extension && SUCCEEDED(extension->get_IsEnabled(&enabled)) && enabled;
}

void TurnOnOrOff(ICoreWebView2BrowserExtension* extension, bool on) {
    if (!extension || IsOn(extension) == on) return;
    extension->Enable(on ? TRUE : FALSE,
                      Callback<ICoreWebView2BrowserExtensionEnableCompletedHandler>([](HRESULT result) -> HRESULT {
                          if (FAILED(result)) LogFailure(L"Turning an extension on or off", result);
                          ExtensionsChanged();
                          return S_OK;
                      }).Get());
}

std::set<std::filesystem::path> g_giving; // the folders the profile is being given
int g_given = 0;                          // goes up as each has been
// The ids of the extensions this browser process's profile didn't have, and was given again.
std::set<std::string> g_missed;
// How often the browser process has died with the profile being given each folder. It would
// die over and over of one it can't take, with every page there is, as each new process is
// given what the last one wasn't done with. The second time is the last, until Winamp starts
// again or the user asks: once may be chance.
std::map<std::filesystem::path, int> g_diedOf;
constexpr int kMostDeaths = 2;

// The first pages of each browser process load once the profile has its extensions, as in
// Chrome, and wait here until then. A page loaded sooner would go without them, and the
// profile being given one can cut it off, leaving its tab blank for good: uBlock Origin Lite
// did that to home pages still waiting for their site's first answer (measured 2026-12-21).
std::vector<std::function<void(HRESULT)>> g_waiting;
bool g_ready = false; // nothing waits any more, in this browser process

void LetPagesLoad(HRESULT result) {
    for (const auto& waiting : std::exchange(g_waiting, {})) waiting(result);
}

void LetPagesLoadOnceGiven() {
    if (!g_giving.empty()) return;
    g_ready = true;
    LetPagesLoad(S_OK);
}

// Gives the profile the extension in a folder.
void GiveToProfile(const std::filesystem::path& folder) {
    ICoreWebView2Profile7* const profile = g_app.extensions.profile.Get();
    if (!profile || g_diedOf[folder] >= kMostDeaths || !g_giving.insert(folder).second) return;
    const HRESULT started = profile->AddBrowserExtension(
        folder.c_str(), Callback<ICoreWebView2ProfileAddBrowserExtensionCompletedHandler>(
                            [folder](HRESULT result, ICoreWebView2BrowserExtension* extension) -> HRESULT {
                                g_giving.erase(folder);
                                ++g_given;
                                if (FAILED(result) || !extension) {
                                    LogFailure(L"Adding the extension in " + folder.filename().native(),
                                               FAILED(result) ? result : E_FAIL);
                                    OnNotTaken(ToUtf8(folder.filename().native()));
                                    LetPagesLoadOnceGiven();
                                    return S_OK;
                                }
                                g_adding.erase(ToUtf8(folder.filename().native()));
                                std::ofstream(folder / kGivenMark, std::ios::binary | std::ios::trunc);
                                // The profile is asked again, rather than `extension`: one that
                                // was off before is off still, and that says it is on.
                                LookAtExtensions();
                                return S_OK;
                            })
                            .Get());
    if (FAILED(started)) {
        g_giving.erase(folder);
        LogFailure(L"Adding the extension in " + folder.filename().native(), started);
    }
}

// Has the user told, once, of each next version that waits to be allowed what it asks for.
void TellOfWaitingVersions() {
    for (const InstalledExtension& extension : g_app.extensions.installed) {
        if (extension.asks.empty()) continue;
        const std::filesystem::path told = FolderOf(ExtensionsDir(), extension.id, kStaged) / kToldMark;
        std::error_code ignored;
        if (std::filesystem::exists(told, ignored) || !PutExtensionsPageBehind()) continue;
        std::ofstream(told, std::ios::binary | std::ios::trunc);
        LogLine(extension.name + L" " + extension.next + L" asks to be allowed more, and waits for that.");
    }
}

// Goes through what the profile has, by id: each extension installed gets what the profile
// knows it by, a folder the profile hasn't been given as it is now or has lost is given to it,
// and one that was removed there goes here as well.
void SortOutProfile(const std::map<std::string, ComPtr<ICoreWebView2BrowserExtension>>& there) {
    const std::filesystem::path dir = ExtensionsDir();
    Extensions& extensions = g_app.extensions;
    const auto handleOf = [&there](std::string_view id) {
        const auto found = there.find(std::string(id));
        return found == there.end() ? nullptr : found->second;
    };
    bool removed = false;
    for (InstalledExtension& extension : extensions.installed) {
        const std::filesystem::path folder = FolderOf(dir, extension.id);
        const bool wasThere = extension.handle != nullptr;
        extension.handle = handleOf(extension.id);
        const bool missed = !extension.handle && !wasThere && g_missed.insert(extension.id).second;
        if (missed || !GivenToProfile(folder)) {
            GiveToProfile(folder);
        } else if (!extension.handle && wasThere) {
            LogLine(L"The extension " + extension.name + L" was removed in the browser.");
            RemoveFolder(dir, extension.id);
            removed = true;
        }
    }
    if (removed) ListInstalled();

    // The helper is there for the others' popups, and isn't needed without them.
    extensions.tabHelper = handleOf(kTabHelperId);
    const bool needed = !extensions.installed.empty();
    const std::filesystem::path helperFolder = dir / kTabHelperFolder;
    if (needed && (!extensions.tabHelper || !GivenToProfile(helperFolder))) GiveToProfile(helperFolder);
    TurnOnOrOff(extensions.tabHelper.Get(), needed);
    ExtensionsChanged();
    TellOfWaitingVersions();
    LetPagesLoadOnceGiven();
}

} // namespace

const InstalledExtension* FindExtension(std::string_view id) noexcept {
    const auto found = std::ranges::find(g_app.extensions.installed, id, &InstalledExtension::id);
    return found == g_app.extensions.installed.end() ? nullptr : &*found;
}

bool IsExtensionOn(const InstalledExtension& extension) noexcept {
    return IsOn(extension.handle.Get());
}

bool IsExtensionOn(std::string_view id) noexcept {
    const InstalledExtension* const extension = FindExtension(id);
    return extension && IsExtensionOn(*extension);
}

bool TabHelperReady() noexcept {
    return IsOn(g_app.extensions.tabHelper.Get());
}

std::wstring ExtensionUrl(std::string_view id, std::wstring_view page) {
    return L"chrome-extension://" + FromUtf8(id) + L"/" + std::wstring(page);
}

std::wstring TabHelperUrl(std::wstring_view targetId) {
    return ExtensionUrl(kTabHelperId, L"tab.html#") + std::wstring(targetId);
}

bool IsTabHelperPage(std::wstring_view url) {
    return url.starts_with(ExtensionUrl(kTabHelperId, L""));
}

void StartExtensions() {
    PutStagedVersionsInPlace();
    WriteTabHelper();
    // Into folders from before the fix, or with an older one.
    for (const std::string& id : InstalledIds(ExtensionsDir())) PutWindowsFixIn(FolderOf(ExtensionsDir(), id));
    ListInstalled();
    if (!g_app.extensions.installed.empty()) StartFetching();
}

void AddExtension(std::string_view id) {
    if (FindExtension(id)) {
        // Removed on the store's page a moment ago, and its files are here still.
        TakeGivenMarkFrom(FolderOf(ExtensionsDir(), id));
        LookAtExtensions();
        return;
    }
    StartFetching();
    if (!g_fetcher.thread) return;
    g_diedOf.erase(FolderOf(ExtensionsDir(), id));
    g_adding.emplace(id);
    {
        const std::scoped_lock lock(g_fetcher.mutex);
        g_fetcher.wanted.emplace_back(id);
    }
    ::SetEvent(g_fetcher.asked);
}

void TurnExtension(const InstalledExtension& extension, bool on) {
    if (extension.handle) {
        TurnOnOrOff(extension.handle.Get(), on);
    } else if (on) { // the profile didn't take it: once more
        const std::filesystem::path folder = FolderOf(ExtensionsDir(), extension.id);
        g_diedOf.erase(folder);
        GiveToProfile(folder);
    }
}

void RemoveExtension(const InstalledExtension& extension) {
    const auto removed = [id = extension.id] {
        RemoveFolder(ExtensionsDir(), id);
        ListInstalled();
        ExtensionsChanged();
    };
    if (!extension.handle) { // the profile hasn't got it
        removed();
        return;
    }
    const HRESULT started = extension.handle->Remove(
        Callback<ICoreWebView2BrowserExtensionRemoveCompletedHandler>([removed](HRESULT result) -> HRESULT {
            if (SUCCEEDED(result)) removed();
            else LogFailure(L"Removing an extension", result);
            return S_OK;
        }).Get());
    if (FAILED(started)) LogFailure(L"Removing an extension", started);
}

void AllowNextVersion(const InstalledExtension& extension) {
    // By the version the user was shown: a newer one may have taken its place meanwhile.
    WriteIfDifferent(FolderOf(ExtensionsDir(), extension.id, kStaged) / kAllowedMark, ToUtf8(extension.next));
    ListInstalled();
    ExtensionsChanged();
}

void StopExtensions() {
    CloseExtensionPopup();
    LetPagesLoad(E_ABORT);
    if (g_fetcher.thread) {
        {
            const std::scoped_lock lock(g_fetcher.mutex);
            ::SetEvent(g_fetcher.stop);
            // Cuts a download short: the thread's call fails at once.
            if (g_fetcher.request) ::WinHttpCloseHandle(std::exchange(g_fetcher.request, nullptr));
        }
        // It holds the DLL until it is done, so it needn't be waited for long.
        ::WaitForSingleObject(g_fetcher.thread, 2000);
        ::CloseHandle(std::exchange(g_fetcher.thread, nullptr));
    }
    g_app.extensions = {};
    FollowBitwarden(); // which has nothing to keep the browser process up for any more
}

void LoadExtensions(ICoreWebView2* webview, std::function<void(HRESULT)> then) {
    const bool first = !g_app.extensions.profile && !g_app.shutDown; // in this browser process
    if (first) g_app.extensions.profile = ProfileOf(webview);
    if (g_ready || !g_app.extensions.profile) {
        then(S_OK);
        return;
    }
    g_waiting.push_back(std::move(then));
    if (first) LookAtExtensions();
}

void LookAtExtensions() {
    ICoreWebView2Profile7* const profile = g_app.extensions.profile.Get();
    if (!profile || g_app.shutDown) return;
    const HRESULT asked = profile->GetBrowserExtensions(
        Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
            [given = g_given](HRESULT result, ICoreWebView2BrowserExtensionList* list) -> HRESULT {
                if (!g_app.extensions.profile) return S_OK; // its process has died
                if (FAILED(result) || !list) {
                    LogFailure(L"Asking what extensions there are", FAILED(result) ? result : E_FAIL);
                    LetPagesLoadOnceGiven();
                    return S_OK;
                }
                if (given != g_given) { // one was given meanwhile, and may not be in this list
                    LookAtExtensions();
                    return S_OK;
                }
                std::map<std::string, ComPtr<ICoreWebView2BrowserExtension>> there;
                UINT count = 0;
                list->get_Count(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2BrowserExtension> extension;
                    if (FAILED(list->GetValueAtIndex(i, &extension)) || !extension) continue;
                    const auto id = ComString(extension.Get(), &ICoreWebView2BrowserExtension::get_Id);
                    if (id) there.emplace(ToUtf8(*id), extension);
                }
                SortOutProfile(there);
                return S_OK;
            })
            .Get());
    if (FAILED(asked)) {
        LogFailure(L"Asking what extensions there are", asked);
        LetPagesLoadOnceGiven();
    }
}

void ForgetExtensions() {
    CloseExtensionPopup();
    const std::set<std::filesystem::path> givenLast = std::exchange(g_giving, {});
    g_missed.clear();
    g_app.extensions.profile.Reset();
    g_app.extensions.tabHelper.Reset();
    for (InstalledExtension& extension : g_app.extensions.installed) extension.handle.Reset();
    ExtensionsChanged(); // the webview that kept the process up went with it, too
    g_ready = false;
    LetPagesLoad(E_ABORT);
    for (const std::filesystem::path& folder : givenLast) {
        if (++g_diedOf[folder] < kMostDeaths) continue;
        LogLine(L"The browser process died twice of being given the extension in " + folder.filename().native() + L".");
        OnNotTaken(ToUtf8(folder.filename().native()));
    }
}

bool OnExtensionsMessage(UINT msg) {
    if (msg == 0 || msg != FetchedMessage()) return false;
    if (g_app.shutDown) return true;
    std::vector<std::pair<std::string, Look>> failed;
    {
        const std::scoped_lock lock(g_fetcher.mutex);
        failed.swap(g_fetcher.failed);
    }
    for (const auto& [id, look] : failed) {
        g_adding.erase(id);
        Tell(look == Look::Theme
                 ? L"The theme wasn't added: themes for Chrome don't work in Exodium."
                 : L"The extension wasn't added: it couldn't be fetched from the Chrome Web Store and checked.");
    }
    ListInstalled();
    LookAtExtensions();
    return true;
}

} // namespace exodium
