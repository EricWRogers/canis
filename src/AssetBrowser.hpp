#pragma once
#include "AssetBrowserIndex.hpp"
#include "AssetBrowserDrop.hpp"
#include <mutex>
#include <Canis/Audio.hpp>
#include <Canis/Editor.hpp>

namespace Canis::Browser
{
struct Imports
{
    std::mutex lock;
    Paths files;
    std::string error;
};
inline void SDLCALL selectedFiles(void *data, const char *const *paths, int)
{
    std::unique_ptr<std::shared_ptr<Imports>> owner(static_cast<std::shared_ptr<Imports> *>(data));
    auto &box = **owner;
    std::lock_guard guard(box.lock);
    if (!paths)
        box.error = SDL_GetError();
    else
        for (; *paths; ++paths) box.files.emplace_back(*paths);
}
} // namespace Canis::Browser
namespace Canis
{
struct Editor::AssetBrowser
{
    using Paths = Browser::Paths;
    Browser::Snapshot index = std::make_shared<Browser::Index>();
    std::future<Browser::Snapshot> scan;
    std::future<bool> encoding;
    std::future<std::map<std::string, DecodedImage>> decoding;
    std::string decodingPath;
    bool createPopup = false;
    double nextScan = 0;
    Browser::Queue queue;
    Paths visible, history = {"assets"}, favorites, recent, clipboard, remove, imports;
    std::set<std::string> failed, force;
    std::shared_ptr<Browser::Imports> picker = std::make_shared<Browser::Imports>();
    std::string folder = "assets", filter, status, reference, preview, collection, tagInput, destination;
    std::map<std::string, std::string> searches;
    std::map<std::string, Paths> tags;
    std::map<std::string, int> colors;
    int sort = 0, zoom = 104;
    bool list = false, reverse = false, dirty = false, focusSearch = false, spin = false, showTree = true,
         resetScroll = false;
    struct Tab
    {
        std::string folder = "assets", search, filter, collection;
        Paths history = {"assets"};
        size_t cursor = 0;
    };
    std::vector<Tab> tabs{Tab{}};
    size_t active = 0;
    size_t cursor = 0;
    Audio::PlaybackHandle playback;
    std::vector<float> waveform;
    void navigate(std::string p, bool record = true)
    {
        if (record && folder != p)
        {
            history.resize(cursor + 1);
            history.push_back(p);
            ++cursor;
        }
        folder = p;
        collection.clear();
        resetScroll = true;
    }
    void touch(const std::string &path)
    {
        std::erase(recent, path);
        recent.insert(recent.begin(), path);
        if (recent.size() > 30) recent.resize(30);
        dirty = true;
    }
    void remap(const std::string &before, const std::string &after)
    {
        auto change = [&](std::string &p) {
            if (Browser::inside(p, before)) p = after + p.substr(before.size());
        };
        for (auto *paths : {&favorites, &recent, &history, &clipboard})
            for (auto &p : *paths) change(p);
        change(folder);
        for (auto &tab : tabs)
        {
            change(tab.folder);
            for (auto &p : tab.history) change(p);
        }
        auto update = [&](auto &table) {
            auto old = table;
            table.clear();
            for (auto &[key, v] : old)
            {
                auto k = key;
                change(k);
                table.emplace(k, v);
            }
        };
        for (auto &[name, paths] : tags)
            for (auto &p : paths) change(p);
        update(colors);
        dirty = true;
        nextScan = 0;
    }
    AssetBrowser()
    {
        std::ifstream in("user_settings/assets.conf");
        std::string kind, key, value;
        while (in >> kind >> std::quoted(key))
        {
            if (kind == "favorite")
                favorites.push_back(key);
            else if (kind == "recent")
                recent.push_back(key);
            else if (kind == "tag")
            {
                in >> std::quoted(value);
                tags[key].push_back(value);
            }
            else if (kind == "search")
                in >> std::quoted(searches[key]);
            else if (kind == "color")
                in >> colors[key];
            else if (kind == "view")
                in >> list >> zoom >> sort >> reverse >> showTree;
        }
        zoom = std::clamp(zoom, 76, 192);
        sort = std::clamp(sort, 0, 3);
    }
    void save()
    {
        if (!dirty) return;
        std::error_code ec;
        std::filesystem::create_directories("user_settings", ec);
        std::ofstream out("user_settings/assets.conf");
        out << "view settings " << list << " " << zoom << " " << sort << " " << reverse << " " << showTree << "\n";
        for (auto &p : favorites) out << "favorite " << std::quoted(p) << "\n";
        for (auto &p : recent) out << "recent " << std::quoted(p) << "\n";
        for (auto &[p, c] : colors) out << "color " << std::quoted(p) << " " << c << "\n";
        for (auto &[p, paths] : tags)
            for (auto &v : paths) out << "tag " << std::quoted(p) << " " << std::quoted(v) << "\n";
        for (auto &[p, v] : searches) out << "search " << std::quoted(p) << " " << std::quoted(v) << "\n";
        if (!out) status = "Could not save browser preferences";
        dirty = false;
    }
};
} // namespace Canis
