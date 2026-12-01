#pragma once
#include "../core/types.h"
#include <vector>
#include <string>

namespace hp {

enum class CaseTransform : int {
    Unchanged = 0,
    Lowercase = 1,
    Uppercase = 2,
    TitleCase = 3
};

struct BatchRenameOptions {
    std::wstring findText;
    std::wstring replaceText;
    bool useRegex = false;
    bool caseSensitive = false;
    std::wstring prefix;
    std::wstring suffix;
    std::wstring templateStr; // optional: e.g. "{name}_{n:03}"
    int startNumber = 1;
    int stepNumber = 1;
    CaseTransform caseMode = CaseTransform::Unchanged;
    bool affectExtension = false;
};

struct BatchRenamePreviewItem {
    std::wstring originalPath;
    std::wstring originalName;
    std::wstring newName;
    std::wstring newPath;
    bool changed = false;
    bool conflict = false;
    std::wstring error;
};

struct BatchRenameRecord {
    std::vector<std::pair<std::wstring, std::wstring>> pairs; // (fromPath, toPath)
};

std::vector<BatchRenamePreviewItem> preview_batch_rename(
    const std::vector<std::wstring>& paths,
    const BatchRenameOptions& opts
);

bool execute_batch_rename(
    const std::vector<BatchRenamePreviewItem>& plan,
    BatchRenameRecord& outUndoRecord,
    std::wstring& outError
);

bool undo_batch_rename(const BatchRenameRecord& record, std::wstring& outError);

} // namespace hp
