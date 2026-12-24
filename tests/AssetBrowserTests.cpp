#include "../src/AssetBrowserIndex.hpp"
#include <iostream>
#include <stdexcept>

using namespace Canis::Browser;
static void check(bool ok, const char *why)
{
    if (!ok) throw std::runtime_error(why);
}

int main()
{
    auto old = fs::current_path();
    auto dir = fs::temp_directory_path() /
               ("canis-browser-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir / "assets/Empty");
    fs::current_path(dir);
    std::ofstream("assets/a.material") << "albedo:\n  uuid: 18446744073709551613\n";
    std::ofstream("assets/a.material.meta") << "UUID: 33\nFileType: MATERIAL\n";
    std::ofstream("assets/a.png") << "pixels";
    std::ofstream("assets/a.png.meta") << "FileType: TEXTURE\nUUID: 18446744073709551613\n";
    std::ofstream("assets/main.scene") << "- path: assets/a.material\n- path: assets/a.material\n  uuid: 1234\n";
    auto a = scan();
    check(a->folders.contains("assets/Empty") && a->files.size() == 3, "empty folders or metadata filtering");
    check(a->files.at("assets/a.png").usedBy == Paths{"assets/a.material"}, "texture UUID");
    check(a->files.at("assets/a.material").usedBy == Paths{"assets/main.scene"},
          "reverse reference deduplication");
    check(a->files.at("assets/main.scene").missing == Paths{"1234"}, "unresolved UUID");
    fs::rename("assets/a.material", "assets/b.material");
    fs::rename("assets/a.material.meta", "assets/b.material.meta");
    auto b = scan(a);
    check(b->files.at("assets/main.scene").missing.size() == 2, "detect broken path after rename");
    check(a->files.contains("assets/a.material"), "snapshot mutated during rescan");
    fs::remove("assets/a.png");
    auto c = scan(b);
    check(c->files.at("assets/b.material").missing.size() == 1, "deleted dependency");
    check(!validName("../escape") && !validName("..") && !validName("a\\b") && validName("My Folder"),
          "rename validation");
    check(!projectPath("assets/../outside") && projectPath("assets/Empty/x"), "project containment");
    std::ofstream("assets/lit.vs") << "vertex";
    std::ofstream("assets/lit.vs.meta") << "FileType: FILE_UNKNOWN\nUUID: 404\n";
    std::ofstream("assets/lit.fs") << "fragment";
    std::ofstream("assets/lit.wgsl") << "return canisLit(v, fragmentUV, false);";
    std::ofstream("assets/path.material") << "shader:\n  path: assets/lit\n";
    std::ofstream("assets/id.material") << "shader:\n  uuid: 404\n";
    auto shaders = scan(c);
    check(shaders->files.at("assets/lit.wgsl").usedBy == Paths{"assets/id.material", "assets/path.material"},
          "WGSL companion dependency by shader UUID and path");
    Queue q;
    q.push("a");
    q.push("b");
    q.push("a");
    check(q.total == 2 && q.take({"b"}) == "b" && q.take({}) == "a" && q.take({}).empty(), "preview priority");
    fs::current_path(old);
    fs::remove_all(dir);
    std::cout << "Asset browser checks passed\n";
}
