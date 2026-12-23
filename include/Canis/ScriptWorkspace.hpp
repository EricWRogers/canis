#pragma once
#include <Canis/ScriptLanguageClient.hpp>
#include <Canis/ScriptDocument.hpp>
#include <memory>
#include <map>
#include <unordered_map>
namespace Canis::ScriptEditing
{
    class Debugger;
    class PlayDebugger;
    struct Workspace
    {
        std::shared_ptr<Debugger> debugger;
        std::shared_ptr<PlayDebugger> playDebugger;
        uint64_t diagnosticRevision = 0;
        std::map<std::string, std::string> analyzed;
        struct Suggestion { std::string label, detail; TextEdit edit; };
        std::vector<Suggestion> suggestions;
        std::string completionPath, completionSnapshot, observedPath, observedText;
        int completionCursor = -1, suggestionIndex = 0, observedCursor = -1;
        double completionChanged = 0;
        bool completionOpen = false, completionPending = false, completionQueued = false;
        bool suggestionScroll = false;
        std::shared_ptr<ScriptLanguageClient> language;
        std::unordered_map<std::string,std::string> managedSynced;
        double lastSync = 0, lastRecovery = 0;
        float zoom = 1.0f;
        bool tools = false, selectionOnly = false, recoveryWritable = true;
        std::string lastSession, buildLog;
        std::vector<Diagnostic> buildDiagnostics;
        std::string replace, filter, panel = "Search", results, resultPath, resultSnapshot;
        std::string renameName, problemFilter;
        bool currentFileOnly = false, errorsOnly = false;
        bool renameApply = false;
        std::string navigatePath;
        int navigateLine = 1, navigateColumn = 1;
        int searchBegin = 0, searchEnd = 0;
        std::string searchPath;
        std::map<std::string, std::vector<Diagnostic>> diagnostics;

        struct Issue
        {
            Diagnostic diagnostic;
            bool live, build;
        };

        // Share one snapshot across the Console, Problems and the editor gutter.
        // Keep the live range and quick fixes when the compiler reports it too.
        const std::vector<Issue>& Issues()
        {
            if (issueRevision == diagnosticRevision) return issues;
            issues.clear();
            using Location = std::tuple<std::string, int, int, int>;
            std::multimap<Location, size_t> locations;
            for (const auto& [file, items] : diagnostics)
                for (const auto& item : items)
                {
                    locations.emplace(Location{file, item.line, item.column, item.severity}, issues.size());
                    issues.push_back({item, true, false});
                }
            for (const auto& item : buildDiagnostics)
            {
                auto [first, last] = locations.equal_range({item.path, item.line, item.column, item.severity});
                std::string_view message = item.message;
                if (auto i = message.find(": "); i != message.npos) message.remove_prefix(i + 2);
                if (auto i = message.rfind(" ["); i != message.npos && message.ends_with(".csproj]"))
                    message = message.substr(0, i);
                auto match = std::find_if(first, last, [&](const auto& entry) {
                    const auto& text = issues[entry.second].diagnostic.message;
                    return text == message || text == item.message;
                });
                if (match != last) issues[match->second].build = true;
                else issues.push_back({item, false, true});
            }
            issueRevision = diagnosticRevision;
            return issues;
        }

    private:
        uint64_t issueRevision = UINT64_MAX;
        std::vector<Issue> issues;
    };
}
