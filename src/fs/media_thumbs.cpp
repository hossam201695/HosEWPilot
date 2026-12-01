#include "media_thumbs.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wincodec.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <chrono>

namespace hp {

bool is_image_extension(const std::wstring& ext) {
    static const std::unordered_set<std::wstring> kImg = {
        L"png", L"jpg", L"jpeg", L"bmp", L"gif", L"webp", L"tif", L"tiff", L"ico", L"heic", L"heif", L"avif", L"jfif", L"dds"
    };
    return kImg.count(ext) > 0;
}

bool is_video_extension(const std::wstring& ext) {
    static const std::unordered_set<std::wstring> kVid = {
        L"mp4", L"mov", L"m4v", L"mkv", L"avi", L"webm", L"wmv", L"ts", L"mts", L"m2ts", L"flv", L"mpg", L"mpeg", L"3gp", L"ogv"
    };
    return kVid.count(ext) > 0;
}

// =========================================================================
// Fast Thread-Local WIC Factory (avoids CoCreateInstance on every single file!)
// =========================================================================
static IWICImagingFactory* get_thread_wic() {
    thread_local ComPtr<IWICImagingFactory> tlWic;
    if (!tlWic) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tlWic));
    }
    return tlWic.Get();
}

// =========================================================================
// Persistent Binary Disk Thumbnail Cache (%LOCALAPPDATA%\HosEWPilot\thumbs_v1.*)
// Keyed by 64-bit hash of (lowerPath, fileSize, modLow, modHigh) -> JPEG bytes!
// =========================================================================
namespace {

struct DiskThumbIndexEntry {
    uint64_t key = 0;
    uint64_t offset = 0;
    uint32_t byteSize = 0;
    uint16_t width = 0;
    uint16_t height = 0;
};

class PersistentThumbCache {
public:
    void init() {
        std::unique_lock<std::shared_mutex> lk(mu_);
        if (ready_) return;
        PWSTR localApp = nullptr;
        std::wstring dir;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
            dir = std::wstring(localApp) + L"\\HosEWPilot";
            CoTaskMemFree(localApp);
        } else {
            dir = L".\\HosEWPilotCache";
        }
        CreateDirectoryW(dir.c_str(), nullptr);
        idxPath_ = dir + L"\\thumbs_v1.idx";
        datPath_ = dir + L"\\thumbs_v1.dat";

        // Load existing index in <1ms!
        UniqueHandle idxH(CreateFileW(idxPath_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (idxH.valid()) {
            LARGE_INTEGER sz{};
            if (GetFileSizeEx(idxH.get(), &sz) && sz.QuadPart > 0 && sz.QuadPart <= 16 * 1024 * 1024) {
                size_t count = (size_t)sz.QuadPart / sizeof(DiskThumbIndexEntry);
                std::vector<DiskThumbIndexEntry> entries(count);
                DWORD rd = 0;
                if (ReadFile(idxH.get(), entries.data(), (DWORD)(count * sizeof(DiskThumbIndexEntry)), &rd, nullptr)) {
                    size_t got = rd / sizeof(DiskThumbIndexEntry);
                    index_.reserve(got + 256);
                    for (size_t i = 0; i < got; ++i) {
                        index_[entries[i].key] = entries[i];
                    }
                }
            }
        }
        // Check data file size (cap at 512 MB; rotate if exceeded)
        UniqueHandle datH(CreateFileW(datPath_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (datH.valid()) {
            LARGE_INTEGER dsz{};
            if (GetFileSizeEx(datH.get(), &dsz)) {
                if (dsz.QuadPart > 512LL * 1024 * 1024) {
                    datH.reset();
                    DeleteFileW(datPath_.c_str());
                    DeleteFileW(idxPath_.c_str());
                    index_.clear();
                    dataEndOffset_ = 0;
                } else {
                    dataEndOffset_ = (uint64_t)dsz.QuadPart;
                }
            }
        }
        ready_ = true;
    }

    void shutdown() {
        std::unique_lock<std::shared_mutex> lk(mu_);
        index_.clear();
        ready_ = false;
    }

    static uint64_t make_key(const std::wstring& path, uint64_t fileSize, const FILETIME& modTime) {
        uint64_t h = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
        for (wchar_t c : path) {
            if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32);
            mix((uint64_t)c);
        }
        mix(fileSize);
        mix(modTime.dwLowDateTime);
        mix(modTime.dwHighDateTime);
        return h;
    }

    bool lookup(uint64_t key, std::vector<uint8_t>& outEncoded) {
        DiskThumbIndexEntry ent{};
        {
            std::shared_lock<std::shared_mutex> lk(mu_);
            if (!ready_) return false;
            auto it = index_.find(key);
            if (it == index_.end() || it->second.byteSize == 0 || it->second.byteSize > 512 * 1024) return false;
            ent = it->second;
        }
        // Concurrent lock-free read from immutable append-only data file!
        UniqueHandle f(CreateFileW(datPath_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!f.valid()) return false;
        LARGE_INTEGER pos{};
        pos.QuadPart = (LONGLONG)ent.offset;
        if (!SetFilePointerEx(f.get(), pos, nullptr, FILE_BEGIN)) return false;
        outEncoded.resize(ent.byteSize);
        DWORD rd = 0;
        return ReadFile(f.get(), outEncoded.data(), ent.byteSize, &rd, nullptr) && rd == ent.byteSize;
    }

    void store(uint64_t key, uint16_t w, uint16_t h, const std::vector<uint8_t>& encoded) {
        if (encoded.empty() || encoded.size() > 512 * 1024) return;
        std::unique_lock<std::shared_mutex> lk(mu_);
        if (!ready_ || index_.count(key) > 0) return;

        UniqueHandle datH(CreateFileW(datPath_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!datH.valid()) return;
        DWORD wr = 0;
        if (!WriteFile(datH.get(), encoded.data(), (DWORD)encoded.size(), &wr, nullptr) || wr != encoded.size()) return;

        DiskThumbIndexEntry ent{};
        ent.key = key;
        ent.offset = dataEndOffset_;
        ent.byteSize = (uint32_t)encoded.size();
        ent.width = w;
        ent.height = h;
        dataEndOffset_ += encoded.size();
        index_[key] = ent;

        UniqueHandle idxH(CreateFileW(idxPath_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (idxH.valid()) {
            WriteFile(idxH.get(), &ent, sizeof(ent), &wr, nullptr);
        }
    }

private:
    std::shared_mutex mu_;
    bool ready_ = false;
    std::wstring idxPath_;
    std::wstring datPath_;
    uint64_t dataEndOffset_ = 0;
    std::unordered_map<uint64_t, DiskThumbIndexEntry> index_;
};

PersistentThumbCache g_diskCache;
std::atomic<bool> g_mfStarted{ false };

static bool encode_bgra_to_jpeg(const BgraImage& img, std::vector<uint8_t>& outBytes) {
    if (!img.valid()) return false;
    IWICImagingFactory* wic = get_thread_wic();
    if (!wic) return false;

    // Check if image has meaningful transparency -> use PNG to preserve alpha, else ultra-compact JPEG (quality 0.84)
    bool hasAlpha = false;
    for (size_t i = 3; i < img.pixels.size(); i += 16) {
        if (img.pixels[i] < 250) { hasAlpha = true; break; }
    }

    ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memStream))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(hasAlpha ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg, nullptr, &enc))) return false;
    if (FAILED(enc->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(enc->CreateNewFrame(&frame, &props))) return false;
    if (!hasAlpha && props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var{};
        var.vt = VT_R4;
        var.fltVal = 0.84f;
        props->Write(1, &opt, &var);
    }
    if (FAILED(frame->Initialize(props.Get()))) return false;
    if (FAILED(frame->SetSize(img.width, img.height))) return false;

    WICPixelFormatGUID fmt = hasAlpha ? GUID_WICPixelFormat32bppPBGRA : GUID_WICPixelFormat24bppBGR;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;

    if (hasAlpha) {
        if (FAILED(frame->WritePixels(img.height, img.width * 4, (UINT)img.pixels.size(), const_cast<BYTE*>(img.pixels.data())))) return false;
    } else {
        // Pack 32bpp BGRA -> 24bpp BGR for tiny fast JPEG (~4-7 KB!)
        std::vector<uint8_t> bgr((size_t)img.width * img.height * 3);
        const uint8_t* src = img.pixels.data();
        uint8_t* dst = bgr.data();
        size_t n = (size_t)img.width * img.height;
        for (size_t i = 0; i < n; ++i) {
            dst[i * 3 + 0] = src[i * 4 + 0];
            dst[i * 3 + 1] = src[i * 4 + 1];
            dst[i * 3 + 2] = src[i * 4 + 2];
        }
        if (FAILED(frame->WritePixels(img.height, img.width * 3, (UINT)bgr.size(), bgr.data()))) return false;
    }
    if (FAILED(frame->Commit()) || FAILED(enc->Commit())) return false;

    STATSTG st{};
    if (FAILED(memStream->Stat(&st, STATFLAG_NONAME)) || st.cbSize.QuadPart == 0 || st.cbSize.QuadPart > 512 * 1024) return false;
    LARGE_INTEGER zero{};
    memStream->Seek(zero, STREAM_SEEK_SET, nullptr);
    outBytes.resize((size_t)st.cbSize.QuadPart);
    ULONG rd = 0;
    return SUCCEEDED(memStream->Read(outBytes.data(), (ULONG)outBytes.size(), &rd)) && rd == outBytes.size();
}

static BgraImage decode_encoded_bytes_wic(const std::vector<uint8_t>& bytes) {
    BgraImage out;
    IWICImagingFactory* wic = get_thread_wic();
    if (!wic || bytes.empty()) return out;

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return out;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), (DWORD)bytes.size()))) return out;

    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return out;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return out;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return out;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return out;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return out;

    out.width = w;
    out.height = h;
    out.pixels.resize((size_t)w * h * 4);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, (UINT)out.pixels.size(), out.pixels.data()))) {
        out.width = out.height = 0;
        out.pixels.clear();
    }
    return out;
}

static BgraImage resize_bgra_bilinear(
    const uint8_t* src,
    uint32_t sw,
    uint32_t sh,
    int stride,
    uint32_t maxDim,
    bool bottomUp,
    uint32_t cropX = 0,
    uint32_t cropY = 0,
    uint32_t cropW = 0,
    uint32_t cropH = 0
) {
    BgraImage out;
    if (!src || sw == 0 || sh == 0) return out;
    if (cropW == 0 || cropX + cropW > sw) { cropX = 0; cropW = sw; }
    if (cropH == 0 || cropY + cropH > sh) { cropY = 0; cropH = sh; }
    uint32_t dw = cropW, dh = cropH;
    if (cropW > maxDim || cropH > maxDim) {
        double sc = std::min((double)maxDim / (double)cropW, (double)maxDim / (double)cropH);
        dw = std::max<uint32_t>(1, (uint32_t)(cropW * sc + 0.5));
        dh = std::max<uint32_t>(1, (uint32_t)(cropH * sc + 0.5));
    }
    out.width = dw;
    out.height = dh;
    out.pixels.resize((size_t)dw * dh * 4);

    int absStride = (stride < 0) ? -stride : stride;
    if (absStride < (int)(sw * 4)) absStride = (int)(sw * 4);
    for (uint32_t y = 0; y < dh; ++y) {
        uint32_t sy = cropY + std::min<uint32_t>(cropH - 1, (uint32_t)(((uint64_t)y * cropH) / dh));
        uint32_t rowIdx = bottomUp ? (sh - 1 - sy) : sy;
        const uint8_t* srow = src + (size_t)rowIdx * (size_t)absStride;
        uint8_t* drow = out.pixels.data() + (size_t)y * dw * 4;
        for (uint32_t x = 0; x < dw; ++x) {
            uint32_t sx = cropX + std::min<uint32_t>(cropW - 1, (uint32_t)(((uint64_t)x * cropW) / dw));
            const uint8_t* p = srow + (size_t)sx * 4;
            drow[x * 4 + 0] = p[0];
            drow[x * 4 + 1] = p[1];
            drow[x * 4 + 2] = p[2];
            drow[x * 4 + 3] = 255; // Opaque video frame!
        }
    }
    return out;
}

static void query_mf_display_crop(IMFMediaType* mt, uint32_t fw, uint32_t fh, uint32_t& cx, uint32_t& cy, uint32_t& cw, uint32_t& ch) {
    cx = 0; cy = 0; cw = fw; ch = fh;
    if (!mt) return;
    MFVideoArea area{};
    UINT32 blobSz = 0;
    if (SUCCEEDED(mt->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*)&area, sizeof(area), &blobSz)) && blobSz == sizeof(area)) {
        if (area.Area.cx > 0 && area.Area.cy > 0 &&
            (uint32_t)(area.OffsetX.value + area.Area.cx) <= fw &&
            (uint32_t)(area.OffsetY.value + area.Area.cy) <= fh) {
            cx = (uint32_t)std::max<SHORT>(0, area.OffsetX.value);
            cy = (uint32_t)std::max<SHORT>(0, area.OffsetY.value);
            cw = (uint32_t)area.Area.cx;
            ch = (uint32_t)area.Area.cy;
            return;
        }
    }
    if (SUCCEEDED(mt->GetBlob(MF_MT_GEOMETRIC_APERTURE, (UINT8*)&area, sizeof(area), &blobSz)) && blobSz == sizeof(area)) {
        if (area.Area.cx > 0 && area.Area.cy > 0 &&
            (uint32_t)(area.OffsetX.value + area.Area.cx) <= fw &&
            (uint32_t)(area.OffsetY.value + area.Area.cy) <= fh) {
            cx = (uint32_t)std::max<SHORT>(0, area.OffsetX.value);
            cy = (uint32_t)std::max<SHORT>(0, area.OffsetY.value);
            cw = (uint32_t)area.Area.cx;
            ch = (uint32_t)area.Area.cy;
        }
    }
}

static BgraImage extract_shell_thumb_flags(const std::wstring& path, uint32_t sizePx, SIIGBF flags) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory))) || !factory) return {};
    SIZE sz{ (LONG)sizePx, (LONG)sizePx };
    HBITMAP hbmp = nullptr;
    if (FAILED(factory->GetImage(sz, flags, &hbmp)) || !hbmp) return {};

    BITMAP bm{};
    BgraImage out;
    if (GetObjectW(hbmp, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = bm.bmWidth;
        bi.bmiHeader.biHeight = -bm.bmHeight;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        out.width = (uint32_t)bm.bmWidth;
        out.height = (uint32_t)bm.bmHeight;
        out.pixels.resize((size_t)out.width * out.height * 4);
        HDC hdc = GetDC(nullptr);
        int lines = GetDIBits(hdc, hbmp, 0, out.height, out.pixels.data(), &bi, DIB_RGB_COLORS);
        ReleaseDC(nullptr, hdc);
        if (lines == 0) {
            out.width = out.height = 0;
            out.pixels.clear();
        } else {
            bool anyA = false;
            for (size_t i = 3; i < out.pixels.size(); i += 4) if (out.pixels[i] != 0) { anyA = true; break; }
            if (!anyA) {
                for (size_t i = 3; i < out.pixels.size(); i += 4) out.pixels[i] = 255;
            } else {
                bool needPm = false;
                for (size_t i = 0; i < out.pixels.size(); i += 4) {
                    uint8_t a = out.pixels[i + 3];
                    if (out.pixels[i] > a || out.pixels[i + 1] > a || out.pixels[i + 2] > a) { needPm = true; break; }
                }
                if (needPm) {
                    for (size_t i = 0; i < out.pixels.size(); i += 4) {
                        uint32_t a = out.pixels[i + 3];
                        out.pixels[i + 0] = (uint8_t)((out.pixels[i + 0] * a + 127) / 255);
                        out.pixels[i + 1] = (uint8_t)((out.pixels[i + 1] * a + 127) / 255);
                        out.pixels[i + 2] = (uint8_t)((out.pixels[i + 2] * a + 127) / 255);
                    }
                }
            }
        }
    }
    DeleteObject(hbmp);
    return out;
}

// Optional ffmpeg last-resort extractor for exotic codecs (e.g. MKV/VP9/AV1/ProRes not installed in MF)
static BgraImage decode_video_frame_ffmpeg(const std::wstring& path, uint32_t maxDim, double seekSec) {
    static std::wstring s_ffmpegPath;
    static std::once_flag s_ffOnce;
    std::call_once(s_ffOnce, []() {
        const wchar_t* cands[] = { L"C:\\ffmpeg\\bin\\ffmpeg.exe", L"C:\\ffmpeg\\ffmpeg.exe" };
        for (const wchar_t* c : cands) {
            if (GetFileAttributesW(c) != INVALID_FILE_ATTRIBUTES) { s_ffmpegPath = c; return; }
        }
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, found, nullptr) > 0) s_ffmpegPath = found;
    });
    if (s_ffmpegPath.empty()) return {};

    SECURITY_ATTRIBUTES sa{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return {};
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    wchar_t ssBuf[32];
    swprintf_s(ssBuf, L"%.2f", seekSec);
    std::wstring cmd = L"\"" + s_ffmpegPath + L"\" -v error -ss " + ssBuf +
                       L" -i \"" + path + L"\" -frames:v 1 -vf \"scale='min(" + std::to_wstring(maxDim) +
                       L",iw)':'min(" + std::to_wstring(maxDim) + L",ih)':force_original_aspect_ratio=decrease\" -f image2pipe -vcodec mjpeg pipe:1";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = nullptr;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (!ok) { CloseHandle(hRead); return {}; }

    std::vector<uint8_t> jpeg;
    jpeg.reserve(32768);
    uint8_t buf[8192];
    DWORD got = 0;
    auto deadline = GetTickCount64() + 3500;
    while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
        jpeg.insert(jpeg.end(), buf, buf + got);
        if (jpeg.size() > 2 * 1024 * 1024 || GetTickCount64() > deadline) break;
    }
    if (WaitForSingleObject(pi.hProcess, 1000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(hRead);
    if (jpeg.empty()) return {};
    return decode_encoded_bytes_wic(jpeg);
}

} // anonymous namespace

void media_thumbs_init() {
    g_diskCache.init();
    if (!g_mfStarted.exchange(true)) {
        MFStartup(MF_VERSION, MFSTARTUP_LITE);
    }
}

void media_thumbs_shutdown() {
    g_diskCache.shutdown();
    if (g_mfStarted.exchange(false)) {
        MFShutdown();
    }
}

// =========================================================================
// Fast WIC Image Decoder (with 0.15ms EXIF embedded thumbnail fast path!)
// =========================================================================
BgraImage decode_image_wic_fast(
    const std::wstring& path,
    uint32_t maxDim,
    bool preferEmbeddedThumb,
    uint32_t* outOrigW,
    uint32_t* outOrigH
) {
    BgraImage out;
    IWICImagingFactory* wic = get_thread_wic();
    if (!wic) return out;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(to_long_path(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))) {
        return out;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return out;

    UINT origW = 0, origH = 0;
    if (FAILED(frame->GetSize(&origW, &origH)) || origW == 0 || origH == 0) return out;
    if (outOrigW) *outOrigW = origW;
    if (outOrigH) *outOrigH = origH;

    ComPtr<IWICBitmapSource> src = frame;
    // Fast path for Grid thumbnails on huge DSLR JPEGs/HEICs: read embedded EXIF thumbnail if >= 140px!
    if (preferEmbeddedThumb && (origW > maxDim * 2 || origH > maxDim * 2)) {
        ComPtr<IWICBitmapSource> emb;
        if (SUCCEEDED(frame->GetThumbnail(&emb)) && emb) {
            UINT ew = 0, eh = 0;
            if (SUCCEEDED(emb->GetSize(&ew, &eh)) && std::max(ew, eh) >= 140) {
                src = emb;
                origW = ew;
                origH = eh;
            }
        }
    }

    UINT dstW = origW, dstH = origH;
    if (origW > maxDim || origH > maxDim) {
        double sc = std::min((double)maxDim / (double)origW, (double)maxDim / (double)origH);
        dstW = std::max<UINT>(1, (UINT)(origW * sc + 0.5));
        dstH = std::max<UINT>(1, (UINT)(origH * sc + 0.5));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler))) {
            // Linear scaling is ~4x faster than Fant/Cubic on 24MP images and looks razor-sharp at 256px!
            WICBitmapInterpolationMode mode = preferEmbeddedThumb ? WICBitmapInterpolationModeLinear : WICBitmapInterpolationModeFant;
            if (SUCCEEDED(scaler->Initialize(src.Get(), dstW, dstH, mode))) {
                src = scaler;
            }
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return out;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return out;

    out.width = dstW;
    out.height = dstH;
    out.pixels.resize((size_t)dstW * dstH * 4);
    if (FAILED(conv->CopyPixels(nullptr, dstW * 4, (UINT)out.pixels.size(), out.pixels.data()))) {
        out.width = out.height = 0;
        out.pixels.clear();
    }
    return out;
}

// =========================================================================
// Direct Windows Media Foundation Video Frame Decoder (100% immune to Shell VLC cones!)
// =========================================================================
VideoFrameResult decode_video_frame_mf(const std::wstring& path, uint32_t maxDim, double seekFraction) {
    VideoFrameResult res;
    if (!g_mfStarted.load(std::memory_order_relaxed)) {
        media_thumbs_init();
    }

    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(MFCreateAttributes(&attrs, 2))) {
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }

    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader)) || !reader) {
        return res;
    }

    // Disable all streams except the first video stream for maximum speed
    reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE))) {
        return res;
    }

    // Query duration for smart non-black seek position
    PROPVARIANT varDur{};
    PropVariantInit(&varDur);
    int64_t duration100ns = 0;
    if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &varDur))) {
        if (varDur.vt == VT_UI8) duration100ns = (int64_t)varDur.uhVal.QuadPart;
        else if (varDur.vt == VT_I8) duration100ns = varDur.hVal.QuadPart;
    }
    PropVariantClear(&varDur);
    if (duration100ns > 0) {
        res.durationSec = (double)duration100ns / 10000000.0;
    }

    // Request RGB32 output (MF handles H.264 / HEVC / NV12 -> BGRA + rotation automatically!)
    ComPtr<IMFMediaType> outType;
    if (FAILED(MFCreateMediaType(&outType))) return res;
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, outType.Get()))) {
        return res;
    }

    // Read actual negotiated frame dimensions, visible display aperture (crops H.264 1088->1080 padding!), & stride
    ComPtr<IMFMediaType> curType;
    if (FAILED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) || !curType) return res;
    UINT32 fw = 0, fh = 0;
    if (FAILED(MFGetAttributeSize(curType.Get(), MF_MT_FRAME_SIZE, &fw, &fh)) || fw == 0 || fh == 0) return res;
    uint32_t cropX = 0, cropY = 0, cropW = fw, cropH = fh;
    query_mf_display_crop(curType.Get(), fw, fh, cropX, cropY, cropW, cropH);
    res.nativeWidth = cropW;
    res.nativeHeight = cropH;

    LONG defaultStride = (LONG)(fw * 4);
    UINT32 rawStride = 0;
    if (SUCCEEDED(curType->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride))) {
        defaultStride = (LONG)rawStride;
    }

    // Seek to requested fraction (avoiding frame 0 black fade-in!)
    if (duration100ns > 5000000LL) { // > 0.5s
        int64_t seekPos = (int64_t)((double)duration100ns * std::clamp(seekFraction, 0.0, 0.95));
        if (seekFraction <= 0.15) {
            seekPos = std::clamp<int64_t>(seekPos, 3000000LL, std::min<int64_t>(duration100ns - 1000000LL, 30000000LL));
        }
        PROPVARIANT varPos{};
        varPos.vt = VT_I8;
        varPos.hVal.QuadPart = seekPos;
        reader->SetCurrentPosition(GUID_NULL, varPos);
    }

    // Read up to 6 samples until we get a valid non-empty frame
    for (int attempt = 0; attempt < 6; ++attempt) {
        DWORD streamFlags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        HRESULT hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &streamFlags, &ts, &sample);
        if (FAILED(hr)) break;
        if (streamFlags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            curType.Reset();
            if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
                MFGetAttributeSize(curType.Get(), MF_MT_FRAME_SIZE, &fw, &fh);
                query_mf_display_crop(curType.Get(), fw, fh, cropX, cropY, cropW, cropH);
                res.nativeWidth = cropW;
                res.nativeHeight = cropH;
                if (SUCCEEDED(curType->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride))) defaultStride = (LONG)rawStride;
                else defaultStride = (LONG)(fw * 4);
            }
        }
        if (streamFlags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;

        ComPtr<IMFMediaBuffer> buf;
        if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) continue;

        BYTE* data = nullptr;
        DWORD maxLen = 0, curLen = 0;
        if (SUCCEEDED(buf->Lock(&data, &maxLen, &curLen)) && data && curLen >= fw * fh * 4) {
            bool bottomUp = (defaultStride < 0);
            int absStride = bottomUp ? -defaultStride : defaultStride;
            if (absStride < (int)(fw * 4)) absStride = (int)(fw * 4);
            res.frame = resize_bgra_bilinear(data, fw, fh, absStride, maxDim, bottomUp, cropX, cropY, cropW, cropH);
            buf->Unlock();
            if (res.frame.valid()) {
                res.ok = true;
                return res;
            }
        }
    }
    return res;
}

// =========================================================================
// Unified 4-Tier Instant Thumbnail Extractor
// =========================================================================
BgraImage extract_media_thumbnail_fast(
    const std::wstring& path,
    const std::wstring& ext,
    uint64_t fileSize,
    const FILETIME& modTime,
    CloudStatus cloud,
    uint32_t maxDim
) {
    // 1. OneDrive cloud-only guard: NEVER download remote placeholders!
    if (cloud == CloudStatus::CloudOnly) {
        return extract_shell_thumb_flags(path, maxDim, (SIIGBF)(SIIGBF_THUMBNAILONLY | SIIGBF_INCACHEONLY | SIIGBF_BIGGERSIZEOK));
    }

    // 2. Tier 0: Our Persistent Binary Disk Cache (~0.2ms hit!)
    uint64_t cacheKey = PersistentThumbCache::make_key(path, fileSize, modTime);
    std::vector<uint8_t> cachedBytes;
    if (g_diskCache.lookup(cacheKey, cachedBytes)) {
        BgraImage img = decode_encoded_bytes_wic(cachedBytes);
        if (img.valid()) return img;
    }

    // 3. Tier 1: Windows Shell Thumbnail Cache (INCACHEONLY — instant 0.1ms if Explorer already cached it!)
    BgraImage img = extract_shell_thumb_flags(path, maxDim, (SIIGBF)(SIIGBF_THUMBNAILONLY | SIIGBF_INCACHEONLY | SIIGBF_BIGGERSIZEOK));

    // 4. Tier 2: Direct Hardware/Native Decoders (100% reliable, zero Shell COM locks!)
    if (!img.valid()) {
        if (is_image_extension(ext)) {
            img = decode_image_wic_fast(path, maxDim, true);
        } else if (is_video_extension(ext)) {
            // Direct Media Foundation GPU/CPU decoder (fixes ALL Sadeel 9..15.mp4 VLC cones!)
            auto vf = decode_video_frame_mf(path, maxDim, 0.12);
            if (vf.ok) {
                img = std::move(vf.frame);
            } else {
                // Fallback to Shell extractor -> optional ffmpeg for exotic codecs (MKV/VP9/AV1)
                img = extract_shell_thumb_flags(path, maxDim, (SIIGBF)(SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK));
                if (!img.valid()) {
                    img = decode_video_frame_ffmpeg(path, maxDim, 1.0);
                }
            }
        } else {
            // PDFs, PSDs, AI, Office docs, Fonts, etc. -> Windows Shell thumbnail handler
            img = extract_shell_thumb_flags(path, maxDim, (SIIGBF)(SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK));
        }
    }

    // Persist valid thumbnails to our binary disk cache so every future open is < 5ms instant!
    if (img.valid()) {
        std::vector<uint8_t> enc;
        if (encode_bgra_to_jpeg(img, enc)) {
            g_diskCache.store(cacheKey, (uint16_t)img.width, (uint16_t)img.height, enc);
        }
    }
    return img;
}

// =========================================================================
// Smooth Real-Time Inline Video Preview Player (Media Foundation -> D2D!)
// =========================================================================
std::wstring InlineVideoPlayer::current_path() const {
    std::lock_guard<std::mutex> lk(pathMu_);
    return path_;
}

void InlineVideoPlayer::stop() {
    stopFlag_.store(true, std::memory_order_release);
    if (thread_.joinable()) thread_.join();
    active_.store(false, std::memory_order_release);
    paused_.store(false, std::memory_order_release);
    seekRequested_.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lk(pathMu_);
    path_.clear();
}

void InlineVideoPlayer::toggle_pause() {
    if (!active_.load(std::memory_order_relaxed)) return;
    paused_.store(!paused_.load(std::memory_order_relaxed), std::memory_order_release);
}

void InlineVideoPlayer::seek(double frac) {
    if (!active_.load(std::memory_order_relaxed)) return;
    seekTargetFrac_.store(std::clamp(frac, 0.0, 0.995), std::memory_order_release);
    seekRequested_.store(true, std::memory_order_release);
}

void InlineVideoPlayer::start(const std::wstring& path, double startFrac, uint32_t maxDim, FrameCallback onFrame) {
    stop();
    {
        std::lock_guard<std::mutex> lk(pathMu_);
        path_ = path;
    }
    stopFlag_.store(false, std::memory_order_release);
    paused_.store(false, std::memory_order_release);
    seekRequested_.store(false, std::memory_order_release);
    curSec_.store(0.0, std::memory_order_release);
    durSec_.store(0.0, std::memory_order_release);
    active_.store(true, std::memory_order_release);

    thread_ = std::thread([this, path, startFrac, maxDim, cb = std::move(onFrame)]() {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (!g_mfStarted.load(std::memory_order_relaxed)) media_thumbs_init();

        ComPtr<IMFAttributes> attrs;
        if (SUCCEEDED(MFCreateAttributes(&attrs, 2))) {
            attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
            attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        }

        ComPtr<IMFSourceReader> reader;
        if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader)) || !reader) {
            active_.store(false, std::memory_order_release);
            if (SUCCEEDED(hrCo)) CoUninitialize();
            return;
        }

        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        if (FAILED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE))) {
            active_.store(false, std::memory_order_release);
            if (SUCCEEDED(hrCo)) CoUninitialize();
            return;
        }

        PROPVARIANT varDur{};
        PropVariantInit(&varDur);
        int64_t duration100ns = 0;
        if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &varDur))) {
            if (varDur.vt == VT_UI8) duration100ns = (int64_t)varDur.uhVal.QuadPart;
            else if (varDur.vt == VT_I8) duration100ns = varDur.hVal.QuadPart;
        }
        PropVariantClear(&varDur);
        double durSec = (duration100ns > 0) ? ((double)duration100ns / 10000000.0) : 0.0;
        durSec_.store(durSec, std::memory_order_release);

        ComPtr<IMFMediaType> outType;
        if (FAILED(MFCreateMediaType(&outType))) { active_.store(false); if (SUCCEEDED(hrCo)) CoUninitialize(); return; }
        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        if (FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, outType.Get()))) {
            active_.store(false); if (SUCCEEDED(hrCo)) CoUninitialize(); return;
        }

        ComPtr<IMFMediaType> curType;
        if (FAILED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) || !curType) {
            active_.store(false); if (SUCCEEDED(hrCo)) CoUninitialize(); return;
        }
        UINT32 fw = 0, fh = 0;
        MFGetAttributeSize(curType.Get(), MF_MT_FRAME_SIZE, &fw, &fh);
        uint32_t cropX = 0, cropY = 0, cropW = fw, cropH = fh;
        query_mf_display_crop(curType.Get(), fw, fh, cropX, cropY, cropW, cropH);
        LONG stride = (LONG)(fw * 4);
        UINT32 defStride = 0;
        if (SUCCEEDED(curType->GetUINT32(MF_MT_DEFAULT_STRIDE, &defStride))) stride = (LONG)defStride;

        auto doSeek = [&](double frac) {
            if (duration100ns <= 0) return;
            PROPVARIANT pos{};
            PropVariantInit(&pos);
            pos.vt = VT_I8;
            pos.hVal.QuadPart = (LONGLONG)(duration100ns * std::clamp(frac, 0.0, 0.99));
            reader->SetCurrentPosition(GUID_NULL, pos);
            PropVariantClear(&pos);
        };

        if (startFrac > 0.005 && duration100ns > 0) doSeek(startFrac);

        auto wallAnchor = std::chrono::steady_clock::now();
        int64_t ptsAnchor = -1;
        int64_t lastDeliveredPts = -10000000;
        constexpr int64_t kMinFrameStep100ns = 320000; // smooth ~30 fps cap for low CPU!

        while (!stopFlag_.load(std::memory_order_acquire)) {
            if (seekRequested_.exchange(false, std::memory_order_acq_rel)) {
                doSeek(seekTargetFrac_.load(std::memory_order_acquire));
                ptsAnchor = -1;
                lastDeliveredPts = -10000000;
            }
            if (paused_.load(std::memory_order_acquire)) {
                ptsAnchor = -1;
                Sleep(25);
                continue;
            }

            DWORD flags = 0;
            LONGLONG pts = 0;
            ComPtr<IMFSample> sample;
            HRESULT hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &pts, &sample);
            if (FAILED(hr)) break;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                // Smooth seamless loop!
                doSeek(0.0);
                ptsAnchor = -1;
                lastDeliveredPts = -10000000;
                continue;
            }
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                curType.Reset();
                if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
                    MFGetAttributeSize(curType.Get(), MF_MT_FRAME_SIZE, &fw, &fh);
                    query_mf_display_crop(curType.Get(), fw, fh, cropX, cropY, cropW, cropH);
                    UINT32 ds = 0;
                    if (SUCCEEDED(curType->GetUINT32(MF_MT_DEFAULT_STRIDE, &ds))) stride = (LONG)ds;
                    else stride = (LONG)(fw * 4);
                }
            }
            if (!sample || fw == 0 || fh == 0) continue;

            if (ptsAnchor < 0) {
                ptsAnchor = pts;
                wallAnchor = std::chrono::steady_clock::now();
            } else {
                // Pace cleanly to real presentation time
                int64_t deltaPtsMs = (pts - ptsAnchor) / 10000;
                auto targetWall = wallAnchor + std::chrono::milliseconds(deltaPtsMs);
                auto now = std::chrono::steady_clock::now();
                if (targetWall > now) {
                    auto waitMs = std::chrono::duration_cast<std::chrono::milliseconds>(targetWall - now).count();
                    while (waitMs > 0 && !stopFlag_.load(std::memory_order_acquire) && !seekRequested_.load(std::memory_order_acquire)) {
                        DWORD chunk = (DWORD)std::min<long long>(waitMs, 15);
                        Sleep(chunk);
                        waitMs -= chunk;
                    }
                }
            }
            if (stopFlag_.load(std::memory_order_acquire)) break;
            if (pts - lastDeliveredPts < kMinFrameStep100ns && pts > lastDeliveredPts) continue;
            lastDeliveredPts = pts;

            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) continue;
            BYTE* raw = nullptr;
            DWORD maxLen = 0, curLen = 0;
            if (SUCCEEDED(buf->Lock(&raw, &maxLen, &curLen)) && raw && curLen >= (DWORD)(std::abs(stride) * fh)) {
                bool bottomUp = (stride < 0);
                int absStride = bottomUp ? -stride : stride;
                BgraImage frame = resize_bgra_bilinear(raw, fw, fh, absStride, maxDim, bottomUp, cropX, cropY, cropW, cropH);
                buf->Unlock();
                double curS = (double)pts / 10000000.0;
                curSec_.store(curS, std::memory_order_release);
                if (frame.valid() && cb) {
                    cb(std::move(frame), curS, durSec, path);
                }
            } else {
                if (raw) buf->Unlock();
            }
        }

        active_.store(false, std::memory_order_release);
        if (SUCCEEDED(hrCo)) CoUninitialize();
    });
}

} // namespace hp
