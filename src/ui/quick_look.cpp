#include "quick_look.h"
#include "../fs/dir_engine.h"
#include "../fs/extra_tools.h"
#include "../fs/media_thumbs.h"
#include <unordered_set>

namespace hp {

static bool is_audio_ext(const std::wstring& ext) {
    return ext == L"mp3" || ext == L"wav" || ext == L"wma" || ext == L"m4a" || ext == L"mid" || ext == L"aac";
}

static bool is_image_ext(const std::wstring& ext) {
    return ext == L"png" || ext == L"jpg" || ext == L"jpeg" || ext == L"bmp" ||
           ext == L"gif" || ext == L"webp" || ext == L"tif" || ext == L"tiff" || ext == L"ico";
}

static bool is_text_ext(const std::wstring& ext) {
    static const std::unordered_set<std::wstring> kExts = {
        L"txt", L"md", L"markdown", L"json", L"xml", L"yaml", L"yml", L"toml", L"ini", L"cfg", L"conf", L"log",
        L"c", L"h", L"cpp", L"hpp", L"cc", L"cxx", L"cs", L"rs", L"py", L"js", L"ts", L"jsx", L"tsx", L"mjs",
        L"html", L"htm", L"css", L"scss", L"sql", L"sh", L"bash", L"ps1", L"bat", L"cmd", L"cmake", L"go",
        L"java", L"kt", L"swift", L"rb", L"php", L"lua", L"srt", L"vtt", L"ass", L"csv", L"tsv", L"svg", L"hlsl", L"glsl"
    };
    return kExts.count(ext) > 0;
}

static bool parse_zip_central_directory(const std::wstring& path, std::vector<ZipEntryInfo>& out) {
    UniqueHandle f(CreateFileW(to_long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f.valid()) return false;
    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(f.get(), &fsz) || fsz.QuadPart < 22) return false;

    uint64_t searchLen = (uint64_t)std::min<LONGLONG>(fsz.QuadPart, 65557);
    LARGE_INTEGER off{};
    off.QuadPart = fsz.QuadPart - (LONGLONG)searchLen;
    SetFilePointerEx(f.get(), off, nullptr, FILE_BEGIN);
    std::vector<uint8_t> tail((size_t)searchLen);
    DWORD rd = 0;
    if (!ReadFile(f.get(), tail.data(), (DWORD)tail.size(), &rd, nullptr) || rd < 22) return false;

    // Locate EOCD signature 0x06054b50
    int64_t eocd = -1;
    for (int64_t i = (int64_t)rd - 22; i >= 0; --i) {
        if (tail[(size_t)i] == 0x50 && tail[(size_t)i + 1] == 0x4B &&
            tail[(size_t)i + 2] == 0x05 && tail[(size_t)i + 3] == 0x06) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) return false;

    uint32_t cdSize = *(uint32_t*)(tail.data() + eocd + 12);
    uint32_t cdOff  = *(uint32_t*)(tail.data() + eocd + 16);
    if (cdSize == 0 || cdSize > 16 * 1024 * 1024 || (uint64_t)cdOff + cdSize > (uint64_t)fsz.QuadPart) return false;

    LARGE_INTEGER cdo{};
    cdo.QuadPart = cdOff;
    SetFilePointerEx(f.get(), cdo, nullptr, FILE_BEGIN);
    std::vector<uint8_t> cd(cdSize);
    if (!ReadFile(f.get(), cd.data(), cdSize, &rd, nullptr) || rd < 46) return false;

    size_t pos = 0;
    while (pos + 46 <= rd && out.size() < 400) {
        if (*(uint32_t*)(cd.data() + pos) != 0x02014B50) break;
        uint16_t flags  = *(uint16_t*)(cd.data() + pos + 8);
        uint32_t comp   = *(uint32_t*)(cd.data() + pos + 20);
        uint32_t uncomp = *(uint32_t*)(cd.data() + pos + 24);
        uint16_t nlen   = *(uint16_t*)(cd.data() + pos + 28);
        uint16_t elen   = *(uint16_t*)(cd.data() + pos + 30);
        uint16_t clen   = *(uint16_t*)(cd.data() + pos + 32);
        if (pos + 46 + nlen > rd) break;

        std::string rawName((const char*)(cd.data() + pos + 46), nlen);
        ZipEntryInfo zi;
        if (flags & (1 << 11)) {
            zi.name = utf8_to_wide(rawName);
        } else {
            // Try UTF-8 first, fallback to CP_ACP
            int sz = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, rawName.data(), (int)rawName.size(), nullptr, 0);
            if (sz > 0) {
                zi.name.resize(sz);
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, rawName.data(), (int)rawName.size(), zi.name.data(), sz);
            } else {
                sz = MultiByteToWideChar(CP_ACP, 0, rawName.data(), (int)rawName.size(), nullptr, 0);
                if (sz > 0) {
                    zi.name.resize(sz);
                    MultiByteToWideChar(CP_ACP, 0, rawName.data(), (int)rawName.size(), zi.name.data(), sz);
                }
            }
        }
        zi.compSize = comp;
        zi.uncompSize = uncomp;
        zi.isDir = (!zi.name.empty() && (zi.name.back() == L'/' || zi.name.back() == L'\\'));
        out.push_back(std::move(zi));
        pos += 46 + nlen + elen + clen;
    }
    return !out.empty();
}

static void decode_text_preview(const std::vector<uint8_t>& raw, std::vector<std::wstring>& outLines, std::wstring& outEnc) {
    std::wstring text;
    if (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
        outEnc = L"UTF-8 BOM";
        text = utf8_to_wide(std::string_view((const char*)raw.data() + 3, raw.size() - 3));
    } else if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        outEnc = L"UTF-16 LE";
        text.assign((const wchar_t*)(raw.data() + 2), (raw.size() - 2) / 2);
    } else if (raw.size() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF) {
        outEnc = L"UTF-16 BE";
        size_t cnt = (raw.size() - 2) / 2;
        text.resize(cnt);
        for (size_t i = 0; i < cnt; ++i) {
            text[i] = (wchar_t)(((uint16_t)raw[2 + i * 2] << 8) | raw[3 + i * 2]);
        }
    } else {
        // Strict UTF-8 validation first; if invalid, fallback to CP_ACP (or Windows-1256 if Arabic system!)
        int sz = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)raw.data(), (int)raw.size(), nullptr, 0);
        if (sz > 0) {
            outEnc = L"UTF-8";
            text.resize(sz);
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)raw.data(), (int)raw.size(), text.data(), sz);
        } else {
            outEnc = L"ANSI";
            sz = MultiByteToWideChar(CP_ACP, 0, (const char*)raw.data(), (int)raw.size(), nullptr, 0);
            if (sz > 0) {
                text.resize(sz);
                MultiByteToWideChar(CP_ACP, 0, (const char*)raw.data(), (int)raw.size(), text.data(), sz);
            }
        }
    }

    // Split into up to 250 lines
    std::wstring line;
    for (wchar_t c : text) {
        if (c == L'\r') continue;
        if (c == L'\n') {
            outLines.push_back(std::move(line));
            line.clear();
            if (outLines.size() >= 250) break;
        } else if (c == L'\t') {
            line += L"    ";
        } else {
            line.push_back(c);
        }
    }
    if (!line.empty() && outLines.size() < 250) outLines.push_back(std::move(line));
}

std::shared_ptr<QuickLookData> load_quick_look_async(const FileEntry& entry, uint64_t generation, double videoSeekFrac) {
    auto d = std::make_shared<QuickLookData>();
    d->path = entry.fullPath;
    d->name = entry.name;
    d->typeLabel = entry.typeLabel;
    d->sizeText = entry.sizeText;
    d->modText = entry.modText;
    d->generation = generation;
    d->videoSeekFrac = videoSeekFrac;
    d->isVirtualZipMember = entry.isVirtualZipEntry;
    d->localPreviewPath = entry.fullPath;

    if (entry.isVirtualZipEntry) {
        if (entry.isDir) {
            d->kind = PreviewKind::Folder;
            d->metadata.emplace_back(L"Archive", filename_of(entry.zipArchivePath));
            d->metadata.emplace_back(L"Inside Path", entry.zipInternalPath);
            return d;
        }
        std::wstring extracted = extract_single_zip_member_to_temp(entry.zipArchivePath, entry.zipInternalPath);
        if (extracted.empty()) {
            d->kind = PreviewKind::Error;
            d->message = L"Cannot preview compressed entry.";
            return d;
        }
        FileEntry tempEntry = entry;
        tempEntry.fullPath = extracted;
        tempEntry.isVirtualZipEntry = false;
        auto inner = load_quick_look_async(tempEntry, generation);
        inner->path = entry.fullPath;
        inner->name = entry.name;
        inner->isVirtualZipMember = true;
        inner->localPreviewPath = extracted;
        return inner;
    }

    if (entry.cloud == CloudStatus::CloudOnly) {
        d->kind = PreviewKind::CloudPlaceholder;
        d->message = L"Online-only cloud file (OneDrive).\nPreview skipped to avoid auto-downloading.";
        d->imageData = extract_shell_thumbnail(entry.fullPath, 384, CloudStatus::CloudOnly);
        return d;
    }

    if (entry.isDir) {
        d->kind = PreviewKind::Folder;
        d->imageData = extract_shell_icon(entry.fullPath, true, true);
        d->metadata.emplace_back(L"Path", entry.fullPath);
        d->metadata.emplace_back(L"Modified", entry.modText);
        if (entry.folderSizeComputed) {
            d->metadata.emplace_back(L"Total Size", format_bytes(entry.size));
            d->metadata.emplace_back(L"Contents", std::to_wstring(entry.folderSubdirs) + L" folders, " + std::to_wstring(entry.folderFiles) + L" files");
        } else if (!entry.isDrive) {
            // Quick immediate 1-level peek (fast!)
            auto snap = enumerate_directory(entry.fullPath, 0, false, false, SortColumn::Name, true);
            d->metadata.emplace_back(L"Direct Items", std::to_wstring(snap->dirCount) + L" folders, " + std::to_wstring(snap->fileCount) + L" files");
            for (size_t i = 0; i < std::min<size_t>(snap->entries.size(), 16); ++i) {
                const auto& ce = snap->entries[i];
                d->textLines.push_back((ce.isDir ? L"[DIR]  " : L"       ") + ce.name);
            }
        }
        return d;
    }

    d->isAudio = is_audio_ext(entry.ext);
    d->isVideo = is_video_extension(entry.ext);

    // FAST PATH 1: Images — crisp 1600px decode via WIC (edge-to-edge full-bleed sharpness!)
    if (is_image_extension(entry.ext)) {
        uint32_t ow = 0, oh = 0;
        d->imageData = decode_image_wic_fast(entry.fullPath, 1600, false, &ow, &oh);
        if (d->imageData.valid()) {
            d->kind = PreviewKind::Image;
            d->origImgW = ow ? ow : d->imageData.width;
            d->origImgH = oh ? oh : d->imageData.height;
            d->metadata.emplace_back(L"Dimensions", std::to_wstring(d->origImgW) + L" × " + std::to_wstring(d->origImgH) + L" px");
            d->metadata.emplace_back(L"Size", entry.sizeText);
            d->metadata.emplace_back(L"Modified", entry.modText);
            d->metadata.emplace_back(L"Created", entry.createdText);
            d->metadata.emplace_back(L"Path", entry.fullPath);
            return d;
        }
    }

    // FAST PATH 2: Videos — direct Media Foundation 1280px frame + duration + native resolution (100% coverage!)
    if (d->isVideo) {
        auto vf = decode_video_frame_mf(entry.fullPath, 1280, videoSeekFrac);
        if (vf.ok) {
            d->kind = PreviewKind::MediaOrDoc;
            d->imageData = std::move(vf.frame);
            d->origImgW = vf.nativeWidth;
            d->origImgH = vf.nativeHeight;
            d->videoDurationSec = vf.durationSec;
            if (vf.nativeWidth > 0) {
                d->metadata.emplace_back(L"Resolution", std::to_wstring(vf.nativeWidth) + L" × " + std::to_wstring(vf.nativeHeight));
            }
            if (vf.durationSec > 0.0) {
                int totalSec = (int)(vf.durationSec + 0.5);
                wchar_t dbuf[64];
                if (totalSec >= 3600) swprintf_s(dbuf, L"%d:%02d:%02d", totalSec / 3600, (totalSec / 60) % 60, totalSec % 60);
                else swprintf_s(dbuf, L"%d:%02d", totalSec / 60, totalSec % 60);
                d->metadata.emplace_back(L"Duration", dbuf);
            }
            d->metadata.emplace_back(L"Size", entry.sizeText);
            d->metadata.emplace_back(L"Modified", entry.modText);
            d->metadata.emplace_back(L"Created", entry.createdText);
            d->metadata.emplace_back(L"Path", entry.fullPath);
            return d;
        }
    }

    if (entry.ext == L"zip") {
        if (parse_zip_central_directory(entry.fullPath, d->zipEntries)) {
            d->kind = PreviewKind::Archive;
            return d;
        }
    }

    if (is_text_ext(entry.ext)) {
        UniqueHandle f(CreateFileW(to_long_path(entry.fullPath).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (f.valid()) {
            constexpr DWORD kMaxPreviewBytes = 64 * 1024;
            std::vector<uint8_t> raw(kMaxPreviewBytes);
            DWORD rd = 0;
            if (ReadFile(f.get(), raw.data(), kMaxPreviewBytes, &rd, nullptr)) {
                raw.resize(rd);
                d->kind = PreviewKind::Text;
                decode_text_preview(raw, d->textLines, d->encodingLabel);
                return d;
            }
        }
    }

    // PDFs, Office docs, PSD, AI, audio, exotic videos: read Shell metadata + high-res thumbnail!
    d->metadata = read_shell_metadata(entry.fullPath);
    d->imageData = extract_media_thumbnail_fast(entry.fullPath, entry.ext, entry.size, entry.modified, entry.cloud, 512);
    if (d->imageData.valid() || !d->metadata.empty()) {
        d->kind = PreviewKind::MediaOrDoc;
        if (!d->imageData.valid()) {
            d->imageData = extract_shell_icon(entry.fullPath, false, true);
        }
        return d;
    }

    // Fallback: check if small unknown file is printable UTF-8 text, else show Hex dump!
    UniqueHandle f(CreateFileW(to_long_path(entry.fullPath).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (f.valid()) {
        std::vector<uint8_t> raw(2048);
        DWORD rd = 0;
        if (ReadFile(f.get(), raw.data(), (DWORD)raw.size(), &rd, nullptr) && rd > 0) {
            raw.resize(rd);
            bool looksBinary = false;
            for (size_t i = 0; i < std::min<size_t>(rd, 512); ++i) {
                if (raw[i] == 0) { looksBinary = true; break; }
            }
            if (!looksBinary) {
                d->kind = PreviewKind::Text;
                decode_text_preview(raw, d->textLines, d->encodingLabel);
                return d;
            }
            d->kind = PreviewKind::Hex;
            d->encodingLabel = L"Binary Hex";
            for (size_t off = 0; off < rd; off += 16) {
                wchar_t line[128];
                int n = swprintf_s(line, L"%04zX  ", off);
                for (size_t k = 0; k < 16; ++k) {
                    if (off + k < rd) n += swprintf_s(line + n, 128 - n, L"%02X ", raw[off + k]);
                    else n += swprintf_s(line + n, 128 - n, L"   ");
                }
                n += swprintf_s(line + n, 128 - n, L" ");
                for (size_t k = 0; k < 16 && off + k < rd; ++k) {
                    uint8_t b = raw[off + k];
                    line[n++] = (b >= 32 && b < 127) ? (wchar_t)b : L'.';
                }
                line[n] = 0;
                d->textLines.emplace_back(line);
            }
            return d;
        }
    }

    d->kind = PreviewKind::Error;
    d->message = L"No preview available.";
    return d;
}

std::vector<std::wstring> load_hex_dump_lines(const std::wstring& path, size_t maxBytes) {
    std::vector<std::wstring> lines;
    if (path.empty() || path == L"This PC") return lines;
    UniqueHandle f(CreateFileW(to_long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f.valid()) return lines;
    std::vector<uint8_t> raw(maxBytes);
    DWORD rd = 0;
    if (!ReadFile(f.get(), raw.data(), (DWORD)raw.size(), &rd, nullptr) || rd == 0) return lines;
    // 8 bytes/row + ASCII column (42 chars) -> 100% readable hex AND ASCII inside normal 360px Inspector!
    lines.reserve((rd + 7) / 8);
    for (size_t off = 0; off < rd; off += 8) {
        wchar_t line[96];
        int n = swprintf_s(line, L"%04zX  ", off);
        for (size_t k = 0; k < 8; ++k) {
            if (off + k < rd) n += swprintf_s(line + n, 96 - n, L"%02X ", raw[off + k]);
            else n += swprintf_s(line + n, 96 - n, L"   ");
        }
        n += swprintf_s(line + n, 96 - n, L" ");
        for (size_t k = 0; k < 8 && off + k < rd; ++k) {
            uint8_t b = raw[off + k];
            line[n++] = (b >= 32 && b < 127) ? (wchar_t)b : L'.';
        }
        line[n] = 0;
        lines.emplace_back(line);
    }
    return lines;
}

} // namespace hp
