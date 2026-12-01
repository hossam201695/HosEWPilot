#pragma once
#include "../core/types.h"
#include "fs_types.h"
#include <ole2.h>
#include <functional>

namespace hp {

struct BgraImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels; // premultiplied BGRA8888 ready for ID2D1Bitmap!
    bool valid() const { return width > 0 && height > 0 && pixels.size() == (size_t)width * height * 4; }
};

// Extract system icon as premultiplied BGRA image (thread-safe on COM STA/MTA worker!)
BgraImage extract_shell_icon(const std::wstring& path, bool isDir, bool largeIcon);
// Extract ultra-sharp 256x256 (SHIL_JUMBO) Windows Shell icon (for crisp zoomed This PC drives, apps, folders!)
BgraImage extract_shell_icon_jumbo(const std::wstring& path, bool isDir);

// Extract high-res shell thumbnail (video frames, PDF first page, images, PSD, Office)
// Respects CloudStatus::CloudOnly (passes SIIGBF_INCACHEONLY so OneDrive NEVER auto-downloads!)
BgraImage extract_shell_thumbnail(const std::wstring& path, uint32_t sizePx, CloudStatus cloud);

// Native Windows Explorer context menu for 1 or more files/folders (or folder background if paths empty)
void show_shell_context_menu(HWND hwnd, const std::wstring& folderPath, const std::vector<std::wstring>& selectedPaths, POINT screenPt);

// Open file / folder via ShellExecuteW
void shell_open_item(HWND hwnd, const std::wstring& path);
void shell_open_properties(HWND hwnd, const std::wstring& path);
void shell_open_terminal(const std::wstring& folderPath);
void shell_reveal_in_explorer(const std::wstring& path);

// Windows Clipboard interop (CF_HDROP + Preferred DropEffect for Explorer Cut/Copy/Paste!)
bool clipboard_set_files(HWND hwnd, const std::vector<std::wstring>& paths, bool isCut);
bool clipboard_get_files(HWND hwnd, std::vector<std::wstring>& outPaths, bool& outIsCut);
bool clipboard_set_text(HWND hwnd, const std::wstring& text);
std::wstring clipboard_get_text(HWND hwnd);

// Start native OLE Drag-and-Drop OUT of HosEW Pilot (into Explorer, Premiere, After Effects, Chrome, etc.)
void start_ole_file_drag(HWND hwnd, const std::vector<std::wstring>& paths);

// OLE IDropTarget for dragging files INTO HosEW Pilot panes or File Shelf
class FileDropTarget : public IDropTarget {
public:
    using DropCallback = std::function<void(const std::vector<std::wstring>& paths, POINT clientPt, bool isMove)>;
    using HoverCallback = std::function<void(bool dragging, POINT clientPt)>;

    FileDropTarget(HWND hwnd, DropCallback onDrop, HoverCallback onHover);
    ~FileDropTarget() = default;

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG   STDMETHODCALLTYPE AddRef() override;
    ULONG   STDMETHODCALLTYPE Release() override;

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragLeave() override;
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;

private:
    static bool extract_hdrop(IDataObject* pDataObj, std::vector<std::wstring>& outPaths);

    std::atomic<ULONG> refCount_{ 1 };
    HWND hwnd_ = nullptr;
    DropCallback onDrop_;
    HoverCallback onHover_;
    bool hasFiles_ = false;
};

// Shell media/document metadata pairs (Duration, Dimensions, Bitrate, Pages, Author, etc.)
std::vector<std::pair<std::wstring, std::wstring>> read_shell_metadata(const std::wstring& path);

} // namespace hp
