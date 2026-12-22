#pragma once
#include <Canis/ScriptDocument.hpp>
#include <Canis/External/tinygltf/json.hpp>
namespace Canis::ScriptEditing
{
// Both services use UTF-8 byte positions. Reject invalid spans rather than
// clamping a stale edit onto a different line.
inline std::vector<TextEdit> DecodeEdits(const std::string &text, const nlohmann::json &changes)
{
    std::vector<TextEdit> edits;
    std::vector<size_t> lines{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n')
            lines.push_back(i + 1);
    auto offset = [&](const auto &point) {
        size_t line = point.value("line", -1), column = point.value("character", -1);
        if (line >= lines.size() || column > text.size())
            throw std::runtime_error("Invalid source position");
        size_t at = lines[line] + column;
        if (at > text.size() || (line + 1 < lines.size() && at >= lines[line + 1]) ||
            (at < text.size() && (text[at] & 0xc0) == 0x80))
            throw std::runtime_error("Invalid UTF-8 offset");
        return (int)at;
    };
    for (const auto &change : changes)
    {
        const auto &range = change.at("range");
        edits.push_back({offset(range.at("start")), offset(range.at("end")), change.at("newText").get<std::string>()});
    }
    return edits;
}

inline bool StageEdits(Document &doc, const std::string &snapshot, std::vector<TextEdit> edits)
{
    if (doc.pendingEdit || snapshot != doc.text || edits.empty())
        return false;
    std::stable_sort(edits.begin(), edits.end(), [](const auto &a, const auto &b) { return a.begin < b.begin; });
    const int begin = edits.front().begin, end = edits.back().end;
    int previous = begin, cursor = doc.cursor;
    std::string replacement;
    for (const auto &edit : edits)
    {
        if (edit.begin < 0 || edit.begin < previous || edit.end < edit.begin || edit.end > (int)snapshot.size())
            return false;
        replacement.append(snapshot, previous, edit.begin - previous);
        replacement += edit.text;
        if (doc.cursor >= edit.end)
            cursor += int(edit.text.size()) - (edit.end - edit.begin);
        else if (doc.cursor > edit.begin)
            cursor = begin + int(replacement.size());
        previous = edit.end;
    }
    if (snapshot.compare(begin, end - begin, replacement) == 0)
        return false;
    doc.pendingEdit = TextEdit{begin, end, std::move(replacement), cursor};
    return true;
}
}
