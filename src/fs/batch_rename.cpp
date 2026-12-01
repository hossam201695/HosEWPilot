#include "batch_rename.h"
#include <regex>
#include <unordered_set>

namespace hp {

static std::wstring apply_case(const std::wstring& s, CaseTransform mode) {
    if (mode == CaseTransform::Unchanged) return s;
    std::wstring out = s;
    if (mode == CaseTransform::Lowercase) {
        for (auto& c : out) c = (wchar_t)towlower(c);
    } else if (mode == CaseTransform::Uppercase) {
        for (auto& c : out) c = (wchar_t)towupper(c);
    } else if (mode == CaseTransform::TitleCase) {
        bool wordStart = true;
        for (auto& c : out) {
            if (iswspace(c) || c == L'_' || c == L'-' || c == L'.') {
                wordStart = true;
            } else {
                c = wordStart ? (wchar_t)towupper(c) : (wchar_t)towlower(c);
                wordStart = false;
            }
        }
    }
    return out;
}

static std::wstring replace_all_literal(const std::wstring& s, const std::wstring& find, const std::wstring& rep, bool caseSens) {
    if (find.empty()) return s;
    std::wstring out;
    if (caseSens) {
        size_t pos = 0, prev = 0;
        while ((pos = s.find(find, prev)) != std::wstring::npos) {
            out.append(s, prev, pos - prev);
            out.append(rep);
            prev = pos + find.size();
        }
        out.append(s, prev, std::wstring::npos);
    } else {
        std::wstring ls = s, lf = find;
        for (auto& c : ls) c = (wchar_t)towlower(c);
        for (auto& c : lf) c = (wchar_t)towlower(c);
        size_t pos = 0, prev = 0;
        while ((pos = ls.find(lf, prev)) != std::wstring::npos) {
            out.append(s, prev, pos - prev);
            out.append(rep);
            prev = pos + lf.size();
        }
        out.append(s, prev, std::wstring::npos);
    }
    return out;
}

static std::wstring expand_template(const std::wstring& tpl, const std::wstring& stem, const std::wstring& ext, int num) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t dateBuf[32];
    swprintf_s(dateBuf, L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);

    std::wstring out;
    for (size_t i = 0; i < tpl.size(); ++i) {
        if (tpl[i] == L'{') {
            size_t end = tpl.find(L'}', i + 1);
            if (end != std::wstring::npos) {
                std::wstring tok = tpl.substr(i + 1, end - i - 1);
                if (tok == L"name") out += stem;
                else if (tok == L"ext") out += ext;
                else if (tok == L"date") out += dateBuf;
                else if (tok == L"n") out += std::to_wstring(num);
                else if (tok.rfind(L"n:", 0) == 0) {
                    int width = _wtoi(tok.c_str() + 2);
                    width = std::clamp(width, 1, 10);
                    wchar_t nb[32];
                    swprintf_s(nb, L"%0*d", width, num);
                    out += nb;
                } else {
                    out += tpl.substr(i, end - i + 1);
                }
                i = end;
                continue;
            }
        }
        out.push_back(tpl[i]);
    }
    return out;
}

std::vector<BatchRenamePreviewItem> preview_batch_rename(
    const std::vector<std::wstring>& paths,
    const BatchRenameOptions& opts
) {
    std::vector<BatchRenamePreviewItem> out;
    out.reserve(paths.size());

    std::optional<std::wregex> rx;
    std::wstring rxError;
    if (opts.useRegex && !opts.findText.empty()) {
        try {
            auto flags = std::regex_constants::ECMAScript;
            if (!opts.caseSensitive) flags |= std::regex_constants::icase;
            rx.emplace(opts.findText, flags);
        } catch (const std::exception& ex) {
            rxError = utf8_to_wide(ex.what());
        }
    }

    std::unordered_set<std::wstring> seenNewLower;
    int curNum = opts.startNumber;

    for (const auto& full : paths) {
        BatchRenamePreviewItem item;
        item.originalPath = full;
        item.originalName = filename_of(full);
        std::wstring parent = parent_path(full);

        std::wstring stem = item.originalName;
        std::wstring dotExt;
        DWORD attr = GetFileAttributesW(to_long_path(full).c_str());
        bool isDir = (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
        if (!isDir && !opts.affectExtension) {
            size_t dot = item.originalName.find_last_of(L'.');
            if (dot != std::wstring::npos && dot > 0) {
                stem = item.originalName.substr(0, dot);
                dotExt = item.originalName.substr(dot);
            }
        }

        std::wstring work = stem;
        if (!opts.templateStr.empty()) {
            std::wstring extClean = dotExt.empty() ? L"" : dotExt.substr(1);
            work = expand_template(opts.templateStr, stem, extClean, curNum);
        }
        if (!opts.findText.empty()) {
            if (opts.useRegex) {
                if (rx.has_value()) {
                    try { work = std::regex_replace(work, *rx, opts.replaceText); }
                    catch (...) { item.error = L"Regex replace error"; }
                } else {
                    item.error = rxError.empty() ? L"Invalid regex" : rxError;
                }
            } else {
                work = replace_all_literal(work, opts.findText, opts.replaceText, opts.caseSensitive);
            }
        }
        work = apply_case(work, opts.caseMode);
        if (!opts.prefix.empty()) work = opts.prefix + work;
        if (!opts.suffix.empty()) work = work + opts.suffix;

        item.newName = work + dotExt;
        item.newPath = join_path(parent, item.newName);
        item.changed = (item.newName != item.originalName);

        // Validate Windows filename legality
        if (item.newName.empty() || item.newName.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos) {
            item.conflict = true;
            item.error = L"Invalid filename characters";
        } else {
            std::wstring lowerKey = item.newPath;
            for (auto& c : lowerKey) c = (wchar_t)towlower(c);
            if (!seenNewLower.insert(lowerKey).second) {
                item.conflict = true;
                item.error = L"Duplicate target name";
            }
        }

        curNum += opts.stepNumber;
        out.push_back(std::move(item));
    }
    return out;
}

bool execute_batch_rename(
    const std::vector<BatchRenamePreviewItem>& plan,
    BatchRenameRecord& outUndoRecord,
    std::wstring& outError
) {
    outUndoRecord.pairs.clear();
    for (const auto& it : plan) {
        if (it.conflict || !it.error.empty()) {
            outError = L"Cannot rename: resolve conflicts first (" + it.error + L").";
            return false;
        }
    }

    // Two-phase rename via unique temp names to safely handle swaps/case-only renames!
    std::vector<std::tuple<std::wstring, std::wstring, std::wstring>> staged; // orig, tmp, dest
    uint64_t tick = GetTickCount64();
    uint32_t seq = 0;

    for (const auto& it : plan) {
        if (!it.changed) continue;
        std::wstring parent = parent_path(it.originalPath);
        wchar_t tmpName[64];
        swprintf_s(tmpName, L".__hpr_%llu_%u.tmp", (unsigned long long)tick, ++seq);
        std::wstring tmpPath = join_path(parent, tmpName);
        if (!MoveFileExW(to_long_path(it.originalPath).c_str(), to_long_path(tmpPath).c_str(), 0)) {
            DWORD err = GetLastError();
            // Rollback phase 1
            for (auto r = staged.rbegin(); r != staged.rend(); ++r) {
                MoveFileExW(to_long_path(std::get<1>(*r)).c_str(), to_long_path(std::get<0>(*r)).c_str(), 0);
            }
            outError = L"Failed to stage rename for " + it.originalName + L" (error " + std::to_wstring(err) + L").";
            return false;
        }
        staged.emplace_back(it.originalPath, tmpPath, it.newPath);
    }

    // Phase 2: tmp -> final destination
    size_t completed = 0;
    for (const auto& [orig, tmp, dest] : staged) {
        if (!MoveFileExW(to_long_path(tmp).c_str(), to_long_path(dest).c_str(), 0)) {
            DWORD err = GetLastError();
            // Rollback everything
            for (size_t i = completed; i > 0; --i) {
                const auto& [o, t, d] = staged[i - 1];
                MoveFileExW(to_long_path(d).c_str(), to_long_path(o).c_str(), 0);
            }
            for (size_t i = completed; i < staged.size(); ++i) {
                const auto& [o, t, d] = staged[i];
                MoveFileExW(to_long_path(t).c_str(), to_long_path(o).c_str(), 0);
            }
            outError = L"Failed to finalize rename to " + filename_of(dest) + L" (error " + std::to_wstring(err) + L").";
            return false;
        }
        outUndoRecord.pairs.emplace_back(orig, dest);
        ++completed;
    }
    return true;
}

bool undo_batch_rename(const BatchRenameRecord& record, std::wstring& outError) {
    std::vector<BatchRenamePreviewItem> rev;
    for (const auto& [orig, dest] : record.pairs) {
        BatchRenamePreviewItem it;
        it.originalPath = dest;
        it.originalName = filename_of(dest);
        it.newPath = orig;
        it.newName = filename_of(orig);
        it.changed = true;
        rev.push_back(std::move(it));
    }
    BatchRenameRecord dummy;
    return execute_batch_rename(rev, dummy, outError);
}

} // namespace hp
