#pragma once
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <memory>
#include <cctype>
#include <sstream>
#include <iomanip>

namespace Canis::Browser
{
namespace fs = std::filesystem;
using Paths = std::vector<std::string>;
using Stamp = fs::file_time_type;
struct File
{
    std::string path, name, type, id;
    Stamp time{}, metaTime{};
    uintmax_t size{};
    Paths ids, links, uses, usedBy, missing;
    bool invalid = false, fresh = false;
};
struct Index
{
    std::map<std::string, File> files;
    std::map<std::string, Paths> folders;
    std::set<std::string> types;
    bool incomplete = false;
};
inline std::string lower(std::string s)
{
    for (char &c : s) c = char(std::tolower((unsigned char)c));
    return s;
}
inline void add(Paths &paths, const std::string &path)
{
    if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
}
inline bool inside(const std::string &path, const std::string &folder)
{
    return path == folder || path.starts_with(folder + "/");
}
inline bool validName(const std::string &name)
{
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == std::string::npos;
}
inline bool projectPath(const fs::path &path)
{
    std::error_code ec;
    auto root = fs::canonical("assets", ec);
    if (ec) return false;
    auto full = fs::weakly_canonical(path, ec);
    return !ec && inside(full.generic_string(), root.generic_string());
}
inline void readFile(File &f)
{
    std::ifstream meta(f.path + ".meta");
    std::string line;
    while (std::getline(meta, line))
    {
        std::istringstream fields(line);
        std::string key;
        fields >> key;
        if (key == "UUID:") fields >> f.id;
        if (key == "FileType:") fields >> f.type;
        if (!f.id.empty() && !f.type.empty()) break;
    }
    f.invalid = f.metaTime != Stamp{} && (f.id.empty() || f.id == "0" || f.type.empty());
    auto ext = lower(fs::path(f.path).extension().string());
    if (f.type.empty() || f.type == "FILE_UNKNOWN" || f.type == "OTHER")
        f.type = ext.empty() ? "Other" : ext.substr(1);
    static const std::set<std::string> text = {
        ".scene",     ".prefab",      ".material",    ".skybox",  ".animator",  ".anim", ".ac2d", ".animclip",
        ".animation", ".shadergraph", ".postprocess", ".terrain", ".gltf",      ".inputactions", ".yaml",
        ".canis",     ".asset",       ".sprite",      ".clip",    ".controller"};
    if (!text.contains(ext)) return;
    std::ifstream in(f.path);
    while (std::getline(in, line))
    {
        for (size_t pos = 0; (pos = line.find("uuid:", pos)) != std::string::npos;)
        {
            pos += 5;
            auto start = line.find_first_not_of(" \t\"'", pos);
            if (start == std::string::npos) break;
            auto id = line.substr(start, line.find_first_not_of("0123456789", start) - start);
            if (!id.empty() && id != "0") add(f.ids, id);
        }
        if (ext == ".gltf")
            for (size_t pos = 0; (pos = line.find("\"uri\"", pos)) != std::string::npos;)
            {
                pos += 5;
                auto start = line.find('"', pos);
                if (start == std::string::npos) break;
                auto end = line.find('"', start + 1);
                if (end == std::string::npos) break;
                auto uri = line.substr(start + 1, end - start - 1);
                if (!uri.starts_with("data:"))
                    add(f.links, (fs::path(f.path).parent_path() / uri).lexically_normal().generic_string());
                pos = end + 1;
            }
        for (size_t pos = 0; (pos = line.find("assets/", pos)) != std::string::npos;)
        {
            auto end = line.find_first_of("\"'\r\n,]}", pos);
            auto p = line.substr(pos, end - pos);
            while (!p.empty() && p.back() == ' ') p.pop_back();
            if (p != f.path) add(f.links, p);
            pos += 7;
        }
    }
}
using Snapshot = std::shared_ptr<const Index>;
inline Snapshot scan(Snapshot previous = {})
{
    auto result = std::make_shared<Index>();
    auto &idx = *result;
    std::map<std::string, std::string> ids;
    std::error_code ec;
    idx.folders["assets"];
    for (fs::recursive_directory_iterator it("assets", ec), end; !ec && it != end; it.increment(ec))
    {
        auto p = it->path();
        if (it->is_symlink(ec) || p.filename() == ".DS_Store" || p.extension() == ".meta") continue;
        auto path = p.generic_string();
        if (it->is_directory(ec))
        {
            idx.folders[p.parent_path().generic_string()].push_back(path);
            idx.folders[path];
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        File &f = idx.files[path];
        f.path = path;
        f.name = p.filename().string();
        f.time = it->last_write_time(ec);
        f.size = it->file_size(ec);
        std::error_code err;
        f.metaTime = fs::last_write_time(path + ".meta", err);
        if (err) f.metaTime = {};
        if (previous && previous->files.contains(path))
        {
            const auto &old = previous->files.at(path);
            if (!old.invalid && f.time == old.time && f.size == old.size && f.metaTime == old.metaTime)
            {
                f = old;
                f.uses.clear();
                f.usedBy.clear();
                f.missing.clear();
            }
            else
                readFile(f);
        }
        else
            readFile(f);
        if (!f.id.empty() && f.id != "0")
        {
            if (!ids.emplace(f.id, path).second) f.invalid = idx.files.at(ids.at(f.id)).invalid = true;
        }
        idx.types.insert(f.type);
    }
    idx.incomplete = bool(ec);
    for (auto &[p, children] : idx.folders) std::sort(children.begin(), children.end());
    for (auto &[p, f] : idx.files)
    {
        for (auto &id : f.ids)
        {
            if (ids.contains(id))
            {
                const auto &target = ids.at(id);
                add(f.uses, target);
                if (target.ends_with(".vs"))
                {
                    auto fragment = fs::path(target).replace_extension(".fs").generic_string();
                    if (idx.files.contains(fragment)) add(f.uses, fragment);
                    auto companion = fs::path(target).replace_extension(".wgsl").generic_string();
                    if (idx.files.contains(companion)) add(f.uses, companion);
                }
            }
            else
                add(f.missing, id);
        }
        for (auto &path : f.links)
        {
            if (idx.files.contains(path))
                add(f.uses, path);
            else if (idx.files.contains(path + ".vs"))
            {
                add(f.uses, path + ".vs");
                if (idx.files.contains(path + ".fs")) add(f.uses, path + ".fs");
                if (idx.files.contains(path + ".wgsl")) add(f.uses, path + ".wgsl");
            }
            else if (!idx.folders.contains(path))
                add(f.missing, path);
        }
        for (auto &dest : f.uses) add(idx.files.at(dest).usedBy, p);
    }
    for (auto &[path, f] : idx.files)
    {
        if (f.type != "MODEL" && f.type != "MATERIAL") continue;
        auto newest = f.time;
        Paths inputs = f.uses;
        if (f.type == "MODEL") add(inputs, "assets/defaults/materials/default.material");
        for (size_t i = 0; i < inputs.size(); i++)
        {
            auto it = idx.files.find(inputs[i]);
            if (it == idx.files.end()) continue;
            newest = std::max(newest, it->second.time);
            for (auto &input : it->second.uses) add(inputs, input);
            if (inputs[i].ends_with(".vs"))
                add(inputs, fs::path(inputs[i]).replace_extension(".fs").generic_string());
        }
        auto cache = fs::path("cache/editor") / (f.type == "MODEL" ? "model_previews" : "material_previews") /
                     "v2" / (f.id + ".png");
        std::error_code err;
        f.fresh = !f.id.empty() && f.id.find_first_not_of("0123456789") == std::string::npos &&
                  fs::last_write_time(cache, err) >= newest && !err;
    }
    return result;
}
struct Queue
{
    Paths order;
    std::set<std::string> pending;
    size_t total = 0;
    void push(const std::string &p)
    {
        if (pending.empty()) total = 0;
        if (pending.insert(p).second)
        {
            order.push_back(p);
            ++total;
        }
    }
    std::string take(const Paths &visible)
    {
        if (order.empty()) return {};
        auto it = order.begin();
        for (auto &p : visible)
            if (pending.contains(p))
            {
                it = std::find(order.begin(), order.end(), p);
                break;
            }
        auto p = *it;
        order.erase(it);
        pending.erase(p);
        return p;
    }
};
} // namespace Canis::Browser
