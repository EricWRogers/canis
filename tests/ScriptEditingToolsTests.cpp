#include <Canis/ScriptEditingTools.hpp>
#include <iostream>
#include <stdexcept>
using namespace Canis::ScriptEditing;
static void Check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
int main()
{
    try
    {
        const std::string declaration = "upperString, scoreText, statusText;";
        auto selected = IdentifierSelection(declaration, 12, 22);
        Check(declaration.substr(selected.first, selected.second - selected.first) == "scoreText", "double click excludes spaces and comma");
        Check(IdentifierSelection(declaration, 22, 12) == selected, "backwards selection");
        Check(IdentifierSelection("thing.member_2()", 6, 14) == std::pair<int,int>{6,14}, "whole identifier including underscore and digits");
        Check(IdentifierSelection("@class,", 0, 7) == std::pair<int,int>{0,6}, "escaped C# identifier");
        Check(IdentifierSelection(", ", 0, 2) == std::pair<int,int>{0,2}, "punctuation-only selection unchanged");
        auto completion = CompleteIdentifier("entity.Tranform;", 11, "Transform");
        Check(completion.begin == 7 && completion.end == 15 && completion.text == "Transform", "completion replaces identifier suffix as well as prefix");
        completion = CompleteIdentifier("entity.", 7, "Name");
        Check(completion.begin == 7 && completion.end == 7 && completion.cursor == 11, "member completion inserts after dot");
        Check(ShouldSuggest("truck->", 7, false) && ShouldSuggest("Canis::", 7, false), "C++ pointer and namespace triggers");
        Check(!ShouldSuggest("truck->", 7, true) && ShouldSuggest("entity.", 7, true), "C# member trigger");
        Check(!ShouldSuggest("1.", 2, false) && !ShouldSuggest("123", 3, true), "ignore numeric literals");
        Check(ShouldSuggest("Tr", 2, true) && !ShouldSuggest("T", 1, false), "two character trigger");
        Check(LocalCompletions("Speed Speed Spin Sp", 19) == std::vector<std::string>{"Speed", "Spin"},
              "local completion deduplicates words and excludes the typed prefix");
        auto edit = IndentLines("one\n  two\nthree", 0, 10, false, false);
        Check(edit.text == "    one\n      two", "selection ending at newline must not indent next line");
        edit = IndentLines("    one\n\ttwo", 0, 12, true, false);
        Check(edit.text == "one\ntwo", "unindent spaces and tabs");
        edit = IndentLines("  one\n  two", 0, 11, false, true);
        Check(edit.text == "  // one\n  // two", "comment selected lines");
        edit = IndentLines(edit.text, 0, edit.text.size(), false, true);
        Check(edit.text == "  one\n  two", "uncomment round trip");
        edit = IndentLines("// one\n\n// two", 0, 14, false, true);
        Check(edit.text == "one\n\ntwo", "uncomment selection containing blank lines");
        edit = ReplaceMatches("aaa aaa tail", "aaa", "x", 0, 7, true);
        Check(edit.text == "x x" && edit.end == 7, "replace bounded selection");
        edit = ReplaceMatches("aa", "a", "aa", 0, 2, true);
        Check(edit.text == "aaaa", "replacement containing query must terminate");
        Check(MatchingBracket("{ \"}\" /* } */ { } }", 0) == 18, "ignore braces in literals and comments");
        Check(MatchingBracket("{ unmatched", 0) == -1, "unmatched bracket");
        std::cout << "Script editing tools tests passed\n";
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
