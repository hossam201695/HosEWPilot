#include "shell_interop.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commoncontrols.h>
#include <propsys.h>
#include <propkey.h>
#include <mutex>
#include <thread>

namespace hp {

static BgraImage hbitmap_to_bgra(HBITMAP hbmp) {
    BgraImage out;
    if (!hbmp) return out;
    BITMAP bm{};
    if (!GetObjectW(hbmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return out;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bm.bmWidth;
    bi.bmiHeader.biHeight = -bm.bmHeight; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out.width = (uint32_t)bm.bmWidth;
    out.height = (uint32_t)bm.bmHeight;
    out.pixels.resize((size_t)out.width * out.height * 4);

    HDC hdc = GetDC(nullptr);
    int lines = GetDIBits(hdc, hbmp, 0, out.height, out.pixels.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (lines == 0) { out.width = out.height = 0; out.pixels.clear(); return out; }

    // Ensure alpha channel is valid & premultiplied for Direct2D
    bool anyAlpha = false;
    for (size_t i = 3; i < out.pixels.size(); i += 4) {
        if (out.pixels[i] != 0) { anyAlpha = true; break; }
    }
    if (!anyAlpha) {
        for (size_t i = 3; i < out.pixels.size(); i += 4) out.pixels[i] = 255;
    } else {
        // Premultiply RGB by A (if straight alpha) — check if any RGB > A
        bool needsPremul = false;
        for (size_t i = 0; i < out.pixels.size(); i += 4) {
            uint8_t a = out.pixels[i + 3];
            if (out.pixels[i] > a || out.pixels[i + 1] > a || out.pixels[i + 2] > a) {
                needsPremul = true;
                break;
            }
        }
        if (needsPremul) {
            for (size_t i = 0; i < out.pixels.size(); i += 4) {
                uint32_t a = out.pixels[i + 3];
                out.pixels[i + 0] = (uint8_t)((out.pixels[i + 0] * a + 127) / 255);
                out.pixels[i + 1] = (uint8_t)((out.pixels[i + 1] * a + 127) / 255);
                out.pixels[i + 2] = (uint8_t)((out.pixels[i + 2] * a + 127) / 255);
            }
        }
    }
    return out;
}

static BgraImage hicon_to_bgra(HICON hicon, uint32_t sizePx) {
    BgraImage out;
    if (!hicon) return out;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = (LONG)sizePx;
    bi.bmiHeader.biHeight = -(LONG)sizePx;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP dib = CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib && bits) {
        HGDIOBJ old = SelectObject(memDc, dib);
        memset(bits, 0, (size_t)sizePx * sizePx * 4);
        DrawIconEx(memDc, 0, 0, hicon, (int)sizePx, (int)sizePx, 0, nullptr, DI_NORMAL);

        out.width = sizePx;
        out.height = sizePx;
        out.pixels.assign((uint8_t*)bits, (uint8_t*)bits + (size_t)sizePx * sizePx * 4);

        bool anyAlpha = false;
        for (size_t i = 3; i < out.pixels.size(); i += 4) {
            if (out.pixels[i] != 0) { anyAlpha = true; break; }
        }
        if (!anyAlpha) {
            // Classic masked icon (GDI leaves alpha=0): extract exact 1-bit opacity mask via DI_MASK!
            memset(bits, 0xFF, (size_t)sizePx * sizePx * 4);
            DrawIconEx(memDc, 0, 0, hicon, (int)sizePx, (int)sizePx, 0, nullptr, DI_MASK);
            const uint8_t* mb = (const uint8_t*)bits;
            for (size_t i = 0; i < out.pixels.size(); i += 4) {
                // In DI_MASK on white: 0 = opaque pixel, 255 = transparent background
                uint8_t a = (mb[i] == 0) ? 255 : 0;
                out.pixels[i + 3] = a;
                if (a == 0) {
                    out.pixels[i + 0] = out.pixels[i + 1] = out.pixels[i + 2] = 0;
                }
            }
        } else {
            // 32-bit ARGB icon: premultiply RGB by A if straight alpha
            bool needsPremul = false;
            for (size_t i = 0; i < out.pixels.size(); i += 4) {
                uint8_t a = out.pixels[i + 3];
                if (out.pixels[i] > a || out.pixels[i + 1] > a || out.pixels[i + 2] > a) { needsPremul = true; break; }
            }
            if (needsPremul) {
                for (size_t i = 0; i < out.pixels.size(); i += 4) {
                    uint32_t a = out.pixels[i + 3];
                    out.pixels[i + 0] = (uint8_t)((out.pixels[i + 0] * a + 127) / 255);
                    out.pixels[i + 1] = (uint8_t)((out.pixels[i + 1] * a + 127) / 255);
                    out.pixels[i + 2] = (uint8_t)((out.pixels[i + 2] * a + 127) / 255);
                }
            }
        }
        SelectObject(memDc, old);
    }
    if (dib) DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return out;
}

BgraImage extract_shell_icon(const std::wstring& path, bool isDir, bool largeIcon) {
    // Serialize SHGetFileInfoW/SHGetImageList calls to avoid shell32 cold-init races across worker threads
    static std::mutex s_iconMu;
    std::lock_guard<std::mutex> lk(s_iconMu);

    SHFILEINFOW sfi{};
    UINT flags = SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES;
    DWORD attrs = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;

    // For drives or special executables/shortcuts/folders with custom icons, query real item
    std::wstring ext = isDir ? L"" : extension_of(path);
    bool queryReal = (path.size() <= 3 && path.size() >= 2 && path[1] == L':') ||
                     (!isDir && (ext == L"exe" || ext == L"ico" || ext == L"lnk"));
    std::wstring queryTarget = path;
    if (queryReal) {
        flags = SHGFI_SYSICONINDEX;
    } else if (!isDir && !ext.empty()) {
        queryTarget = L"file." + ext;
    }

    if (!SHGetFileInfoW(queryTarget.c_str(), attrs, &sfi, sizeof(sfi), flags)) {
        return {};
    }

    int listType = largeIcon ? SHIL_EXTRALARGE : SHIL_LARGE;
    ComPtr<IImageList> il;
    if (FAILED(SHGetImageList(listType, IID_PPV_ARGS(&il))) || !il) return {};

    HICON hIcon = nullptr;
    if (FAILED(il->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) || !hIcon) return {};
    BgraImage img = hicon_to_bgra(hIcon, largeIcon ? 48 : 32);
    DestroyIcon(hIcon);
    return img;
}

BgraImage extract_shell_icon_jumbo(const std::wstring& path, bool isDir) {
    static std::mutex s_jumboMu;
    std::lock_guard<std::mutex> lk(s_jumboMu);

    SHFILEINFOW sfi{};
    UINT flags = SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES;
    DWORD attrs = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;

    std::wstring ext = isDir ? L"" : extension_of(path);
    bool isDrive = (path.size() <= 3 && path.size() >= 2 && path[1] == L':');
    bool queryReal = isDrive || (!isDir && (ext == L"exe" || ext == L"ico" || ext == L"lnk"));
    std::wstring queryTarget = path;
    if (queryReal) {
        flags = SHGFI_SYSICONINDEX;
    } else if (!isDir && !ext.empty()) {
        queryTarget = L"file." + ext;
    }

    if (!SHGetFileInfoW(queryTarget.c_str(), attrs, &sfi, sizeof(sfi), flags)) {
        return {};
    }

    ComPtr<IImageList> il;
    if (FAILED(SHGetImageList(SHIL_JUMBO, IID_PPV_ARGS(&il))) || !il) {
        return extract_shell_icon(path, isDir, true);
    }

    HICON hIcon = nullptr;
    if (FAILED(il->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) || !hIcon) {
        return extract_shell_icon(path, isDir, true);
    }
    BgraImage img = hicon_to_bgra(hIcon, 256);
    DestroyIcon(hIcon);
    if (!img.valid()) return img;

    // Detect legacy icons that Windows places in the top-left 48x48 of a 256x256 JUMBO canvas and crop tightly!
    uint32_t maxX = 0, maxY = 0;
    for (uint32_t y = 0; y < img.height; ++y) {
        const uint8_t* row = img.pixels.data() + (size_t)y * img.width * 4;
        for (uint32_t x = 0; x < img.width; ++x) {
            if (row[x * 4 + 3] > 8) {
                if (x > maxX) maxX = x;
                if (y > maxY) maxY = y;
            }
        }
    }
    if (maxX > 0 && maxY > 0 && maxX < 100 && maxY < 100) {
        uint32_t cropDim = std::min<uint32_t>(256, std::max(maxX, maxY) + 2);
        BgraImage cropped;
        cropped.width = cropDim;
        cropped.height = cropDim;
        cropped.pixels.resize((size_t)cropDim * cropDim * 4);
        for (uint32_t y = 0; y < cropDim; ++y) {
            memcpy(cropped.pixels.data() + (size_t)y * cropDim * 4,
                   img.pixels.data() + (size_t)y * img.width * 4,
                   (size_t)cropDim * 4);
        }
        return cropped;
    }
    return img;
}

BgraImage extract_shell_thumbnail(const std::wstring& path, uint32_t sizePx, CloudStatus cloud) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory))) || !factory) {
        return {};
    }
    SIZE sz{ (LONG)sizePx, (LONG)sizePx };
    // CRITICAL FOR ONEDRIVE: For cloud-only placeholders, use SIIGBF_INCACHEONLY so Windows never triggers downloads!
    SIIGBF flags = SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK;
    if (cloud == CloudStatus::CloudOnly) {
        flags = (SIIGBF)(flags | SIIGBF_INCACHEONLY);
    }
    HBITMAP hbmp = nullptr;
    HRESULT hr = factory->GetImage(sz, flags, &hbmp);
    if (FAILED(hr) || !hbmp) return {};
    BgraImage img = hbitmap_to_bgra(hbmp);
    DeleteObject(hbmp);
    return img;
}

// =========================================================================
// Native Windows Shell Context Menu (IContextMenu3)
// =========================================================================
static IContextMenu2* g_activeMenu2 = nullptr;
static IContextMenu3* g_activeMenu3 = nullptr;
static WNDPROC g_origMenuWndProc = nullptr;

static LRESULT CALLBACK context_menu_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_activeMenu3) {
        LRESULT lres = 0;
        if (SUCCEEDED(g_activeMenu3->HandleMenuMsg2(msg, wp, lp, &lres))) return lres;
    } else if (g_activeMenu2) {
        if (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM || msg == WM_MEASUREITEM) {
            if (SUCCEEDED(g_activeMenu2->HandleMenuMsg(msg, wp, lp))) return 0;
        }
    }
    return CallWindowProcW(g_origMenuWndProc, hwnd, msg, wp, lp);
}

void show_shell_context_menu(HWND hwnd, const std::wstring& folderPath, const std::vector<std::wstring>& selectedPaths, POINT screenPt) {
    if (folderPath.empty() || folderPath == L"This PC") return;

    ComPtr<IShellFolder> desktop;
    if (FAILED(SHGetDesktopFolder(&desktop))) return;

    PIDLIST_ABSOLUTE folderPidl = nullptr;
    if (FAILED(SHParseDisplayName(folderPath.c_str(), nullptr, &folderPidl, 0, nullptr)) || !folderPidl) return;

    ComPtr<IShellFolder> folder;
    HRESULT hr = desktop->BindToObject(folderPidl, nullptr, IID_PPV_ARGS(&folder));
    ComPtr<IContextMenu> ctxMenu;

    std::vector<PITEMID_CHILD> childPidls;
    if (SUCCEEDED(hr) && folder) {
        if (selectedPaths.empty()) {
            // Folder background context menu
            hr = folder->CreateViewObject(hwnd, IID_PPV_ARGS(&ctxMenu));
        } else {
            for (const auto& sp : selectedPaths) {
                std::wstring nm = filename_of(sp);
                PIDLIST_RELATIVE rel = nullptr;
                if (SUCCEEDED(folder->ParseDisplayName(hwnd, nullptr, nm.data(), nullptr, &rel, nullptr)) && rel) {
                    childPidls.push_back((PITEMID_CHILD)rel);
                }
            }
            if (!childPidls.empty()) {
                hr = folder->GetUIObjectOf(hwnd, (UINT)childPidls.size(), (LPCITEMIDLIST*)childPidls.data(), IID_IContextMenu, nullptr, (void**)ctxMenu.GetAddressOf());
            }
        }
    }

    if (SUCCEEDED(hr) && ctxMenu) {
        HMENU hMenu = CreatePopupMenu();
        if (hMenu) {
            UINT qFlags = CMF_NORMAL | CMF_EXPLORE;
            if (GetKeyState(VK_SHIFT) < 0) qFlags |= CMF_EXTENDEDVERBS;
            if (SUCCEEDED(ctxMenu->QueryContextMenu(hMenu, 0, 1, 0x7FFF, qFlags))) {
                ComPtr<IContextMenu2> cm2;
                ComPtr<IContextMenu3> cm3;
                ctxMenu.As(&cm2);
                ctxMenu.As(&cm3);

                g_activeMenu2 = cm2.Get();
                g_activeMenu3 = cm3.Get();
                g_origMenuWndProc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)context_menu_subclass_proc);

                UINT cmd = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenPt.x, screenPt.y, hwnd, nullptr);

                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)g_origMenuWndProc);
                g_activeMenu2 = nullptr;
                g_activeMenu3 = nullptr;

                if (cmd >= 1 && cmd <= 0x7FFF) {
                    CMINVOKECOMMANDINFOEX ici{};
                    ici.cbSize = sizeof(ici);
                    ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
                    ici.hwnd = hwnd;
                    ici.lpVerb = MAKEINTRESOURCEA(cmd - 1);
                    ici.lpVerbW = MAKEINTRESOURCEW(cmd - 1);
                    ici.nShow = SW_SHOWNORMAL;
                    ici.ptInvoke = screenPt;
                    ctxMenu->InvokeCommand((LPCMINVOKECOMMANDINFO)&ici);
                }
            }
            DestroyMenu(hMenu);
        }
    }

    for (auto* p : childPidls) CoTaskMemFree(p);
    CoTaskMemFree(folderPidl);
}

void shell_open_item(HWND hwnd, const std::wstring& path) {
    // Instant 0ms non-blocking async Shell launch! Prevents 100-300ms UI thread stall when opening apps/videos/photos!
    AllowSetForegroundWindow(ASFW_ANY);
    std::wstring pCopy = path;
    std::wstring dirCopy = parent_path(path);
    std::thread([hwnd, pCopy = std::move(pCopy), dirCopy = std::move(dirCopy)]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_ASYNCOK | SEE_MASK_FLAG_DDEWAIT;
        sei.hwnd = hwnd;
        sei.lpVerb = L"open";
        sei.lpFile = pCopy.c_str();
        sei.lpDirectory = (dirCopy != L"This PC" && !dirCopy.empty()) ? dirCopy.c_str() : nullptr;
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei)) {
            // Fallback with null verb (handles custom shell associations cleanly)
            sei.lpVerb = nullptr;
            ShellExecuteExW(&sei);
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }).detach();
}

void shell_open_properties(HWND hwnd, const std::wstring& path) {
    std::wstring pCopy = path;
    std::thread([hwnd, pCopy = std::move(pCopy)]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_ASYNCOK;
        sei.hwnd = hwnd;
        sei.lpVerb = L"properties";
        sei.lpFile = pCopy.c_str();
        sei.nShow = SW_SHOW;
        ShellExecuteExW(&sei);
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }).detach();
}

void shell_open_terminal(const std::wstring& folderPath) {
    AllowSetForegroundWindow(ASFW_ANY);
    std::wstring dir = (folderPath.empty() || folderPath == L"This PC") ? L"C:\\" : folderPath;
    std::thread([dir = std::move(dir)]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        std::wstring args = L"-d \"" + dir + L"\"";
        HINSTANCE res = ShellExecuteW(nullptr, L"open", L"wt.exe", args.c_str(), dir.c_str(), SW_SHOWNORMAL);
        if ((INT_PTR)res <= 32) {
            ShellExecuteW(nullptr, L"open", L"powershell.exe", nullptr, dir.c_str(), SW_SHOWNORMAL);
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }).detach();
}

void shell_reveal_in_explorer(const std::wstring& path) {
    AllowSetForegroundWindow(ASFW_ANY);
    std::wstring pCopy = path;
    std::thread([pCopy = std::move(pCopy)]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        std::wstring args = L"/select,\"" + pCopy + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }).detach();
}

// =========================================================================
// Windows Clipboard (CF_HDROP + Preferred DropEffect)
// =========================================================================
bool clipboard_set_files(HWND hwnd, const std::vector<std::wstring>& paths, bool isCut) {
    if (paths.empty()) return false;
    size_t chars = 1; // final double null
    for (const auto& p : paths) chars += p.size() + 1;
    size_t totalBytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);

    HGLOBAL hDrop = GlobalAlloc(GHND | GMEM_SHARE, totalBytes);
    if (!hDrop) return false;
    auto* df = (DROPFILES*)GlobalLock(hDrop);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    wchar_t* dst = (wchar_t*)((uint8_t*)df + sizeof(DROPFILES));
    for (const auto& p : paths) {
        memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
        dst += p.size() + 1;
    }
    *dst = 0;
    GlobalUnlock(hDrop);

    HGLOBAL hEff = GlobalAlloc(GHND | GMEM_SHARE, sizeof(DWORD));
    if (hEff) {
        DWORD* eff = (DWORD*)GlobalLock(hEff);
        *eff = isCut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        GlobalUnlock(hEff);
    }

    if (!OpenClipboard(hwnd)) {
        GlobalFree(hDrop);
        if (hEff) GlobalFree(hEff);
        return false;
    }
    EmptyClipboard();
    SetClipboardData(CF_HDROP, hDrop);
    if (hEff) {
        UINT cfEff = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
        SetClipboardData(cfEff, hEff);
    }
    CloseClipboard();
    return true;
}

bool clipboard_get_files(HWND hwnd, std::vector<std::wstring>& outPaths, bool& outIsCut) {
    outPaths.clear();
    outIsCut = false;
    if (!IsClipboardFormatAvailable(CF_HDROP)) return false;
    if (!OpenClipboard(hwnd)) return false;

    HDROP hDrop = (HDROP)GetClipboardData(CF_HDROP);
    if (hDrop) {
        UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < cnt; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            std::wstring p(len, L'\0');
            DragQueryFileW(hDrop, i, p.data(), len + 1);
            outPaths.push_back(std::move(p));
        }
    }
    UINT cfEff = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    HGLOBAL hEff = GetClipboardData(cfEff);
    if (hEff) {
        DWORD* eff = (DWORD*)GlobalLock(hEff);
        if (eff) {
            outIsCut = ((*eff & DROPEFFECT_MOVE) != 0);
            GlobalUnlock(hEff);
        }
    }
    CloseClipboard();
    return !outPaths.empty();
}

bool clipboard_set_text(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    if (hg) {
        void* p = GlobalLock(hg);
        memcpy(p, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(hg);
        SetClipboardData(CF_UNICODETEXT, hg);
    }
    CloseClipboard();
    return true;
}

std::wstring clipboard_get_text(HWND hwnd) {
    std::wstring out;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return out;
    if (!OpenClipboard(hwnd)) return out;
    HGLOBAL hg = GetClipboardData(CF_UNICODETEXT);
    if (hg) {
        const wchar_t* p = (const wchar_t*)GlobalLock(hg);
        if (p) {
            out = p;
            GlobalUnlock(hg);
        }
    }
    CloseClipboard();
    return out;
}

// =========================================================================
// OLE Drag OUT (IDropSource + Shell IDataObject)
// =========================================================================
class SimpleDropSource : public IDropSource {
    std::atomic<ULONG> ref_{ 1 };
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IDropSource) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL fEsc, DWORD grfKey) override {
        if (fEsc) return DRAGDROP_S_CANCEL;
        if (!(grfKey & MK_LBUTTON)) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};

void start_ole_file_drag(HWND hwnd, const std::vector<std::wstring>& paths) {
    if (paths.empty()) return;
    std::wstring folder = parent_path(paths[0]);
    if (folder.empty() || folder == L"This PC") return;

    ComPtr<IShellFolder> desktop, sf;
    if (FAILED(SHGetDesktopFolder(&desktop))) return;
    PIDLIST_ABSOLUTE folderPidl = nullptr;
    if (FAILED(SHParseDisplayName(folder.c_str(), nullptr, &folderPidl, 0, nullptr)) || !folderPidl) return;

    std::vector<PITEMID_CHILD> children;
    if (SUCCEEDED(desktop->BindToObject(folderPidl, nullptr, IID_PPV_ARGS(&sf))) && sf) {
        for (const auto& p : paths) {
            std::wstring nm = filename_of(p);
            PIDLIST_RELATIVE rel = nullptr;
            if (SUCCEEDED(sf->ParseDisplayName(hwnd, nullptr, nm.data(), nullptr, &rel, nullptr)) && rel) {
                children.push_back((PITEMID_CHILD)rel);
            }
        }
        if (!children.empty()) {
            ComPtr<IDataObject> dataObj;
            if (SUCCEEDED(sf->GetUIObjectOf(hwnd, (UINT)children.size(), (LPCITEMIDLIST*)children.data(), IID_IDataObject, nullptr, (void**)dataObj.GetAddressOf())) && dataObj) {
                ComPtr<IDropSource> src;
                src.Attach(new SimpleDropSource());
                DWORD eff = 0;
                DoDragDrop(dataObj.Get(), src.Get(), DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &eff);
            }
        }
    }
    for (auto* c : children) CoTaskMemFree(c);
    CoTaskMemFree(folderPidl);
}

// =========================================================================
// OLE Drop IN (FileDropTarget)
// =========================================================================
FileDropTarget::FileDropTarget(HWND hwnd, DropCallback onDrop, HoverCallback onHover)
    : hwnd_(hwnd), onDrop_(std::move(onDrop)), onHover_(std::move(onHover)) {}

HRESULT STDMETHODCALLTYPE FileDropTarget::QueryInterface(REFIID riid, void** ppv) {
    if (riid == IID_IUnknown || riid == IID_IDropTarget) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE FileDropTarget::AddRef() { return ++refCount_; }
ULONG STDMETHODCALLTYPE FileDropTarget::Release() { ULONG r = --refCount_; if (r == 0) delete this; return r; }

bool FileDropTarget::extract_hdrop(IDataObject* pDataObj, std::vector<std::wstring>& outPaths) {
    outPaths.clear();
    if (!pDataObj) return false;
    FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM stg{};
    if (FAILED(pDataObj->GetData(&fmt, &stg))) return false;
    HDROP hDrop = (HDROP)GlobalLock(stg.hGlobal);
    if (hDrop) {
        UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < cnt; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            std::wstring p(len, L'\0');
            DragQueryFileW(hDrop, i, p.data(), len + 1);
            outPaths.push_back(std::move(p));
        }
        GlobalUnlock(stg.hGlobal);
    }
    ReleaseStgMedium(&stg);
    return !outPaths.empty();
}

HRESULT STDMETHODCALLTYPE FileDropTarget::DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) {
    FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    hasFiles_ = (pDataObj && SUCCEEDED(pDataObj->QueryGetData(&fmt)));
    if (!hasFiles_) { *pdwEffect = DROPEFFECT_NONE; return S_OK; }
    *pdwEffect = (grfKeyState & MK_CONTROL) ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
    POINT cp{ pt.x, pt.y };
    ScreenToClient(hwnd_, &cp);
    if (onHover_) onHover_(true, cp);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FileDropTarget::DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) {
    if (!hasFiles_) { *pdwEffect = DROPEFFECT_NONE; return S_OK; }
    *pdwEffect = (grfKeyState & MK_CONTROL) ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
    POINT cp{ pt.x, pt.y };
    ScreenToClient(hwnd_, &cp);
    if (onHover_) onHover_(true, cp);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FileDropTarget::DragLeave() {
    hasFiles_ = false;
    if (onHover_) onHover_(false, { 0, 0 });
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FileDropTarget::Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) {
    POINT cp{ pt.x, pt.y };
    ScreenToClient(hwnd_, &cp);
    if (onHover_) onHover_(false, cp);
    std::vector<std::wstring> paths;
    if (extract_hdrop(pDataObj, paths) && !paths.empty()) {
        bool isMove = (grfKeyState & MK_SHIFT) != 0 || !(grfKeyState & MK_CONTROL);
        *pdwEffect = isMove ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        if (onDrop_) onDrop_(paths, cp, isMove);
    } else {
        *pdwEffect = DROPEFFECT_NONE;
    }
    return S_OK;
}

// =========================================================================
// Windows Shell Property Store Metadata Reader (Video/Audio/Image/PDF/Office)
// =========================================================================
std::vector<std::pair<std::wstring, std::wstring>> read_shell_metadata(const std::wstring& path) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store))) || !store) {
        return out;
    }

    struct KeyLabel { PROPERTYKEY key; const wchar_t* label; };
    const KeyLabel keys[] = {
        { PKEY_Image_Dimensions,         L"Dimensions" },
        { PKEY_Media_Duration,           L"Duration" },
        { PKEY_Video_FrameWidth,         L"Video Width" },
        { PKEY_Video_FrameHeight,        L"Video Height" },
        { PKEY_Video_FrameRate,          L"Frame Rate" },
        { PKEY_Video_TotalBitrate,       L"Total Bitrate" },
        { PKEY_Audio_EncodingBitrate,    L"Audio Bitrate" },
        { PKEY_Audio_SampleRate,         L"Sample Rate" },
        { PKEY_Document_PageCount,       L"Pages" },
        { PKEY_Author,                   L"Author" },
        { PKEY_Title,                    L"Title" },
        { PKEY_Music_Artist,             L"Artist" },
        { PKEY_Music_AlbumTitle,         L"Album" },
    };

    for (const auto& kl : keys) {
        PROPVARIANT pv{};
        PropVariantInit(&pv);
        if (SUCCEEDED(store->GetValue(kl.key, &pv)) && pv.vt != VT_EMPTY) {
            wchar_t formatted[256]{};
            if (SUCCEEDED(PSFormatForDisplay(kl.key, pv, PDFF_DEFAULT, formatted, 255)) && formatted[0]) {
                out.emplace_back(kl.label, formatted);
            }
            PropVariantClear(&pv);
        }
    }
    return out;
}

} // namespace hp
