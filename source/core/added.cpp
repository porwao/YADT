// SPDX-License-Identifier: GPL-3.0-or-later
#include "added.hpp"

#include <algorithm>
#include <cstdio>
#include <dirent.h>
#include <map>
#include <strings.h>
#include <sys/stat.h>

namespace yadt {

namespace {

struct Entry {
    std::string name, path;
    bool folder;
    u64 size;
};

std::vector<Entry> list(const std::string& folder)
{
    std::vector<Entry> entries;
    DIR* dir = opendir((folder + "/").c_str());
    if (!dir)
        return entries;
    while (const dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name, path = folder + "/" + name;
        struct stat info;
        if (name[0] != '.' && !stat(path.c_str(), &info))
            entries.push_back({ name, path, S_ISDIR(info.st_mode), static_cast<u64>(info.st_size) });
    }
    closedir(dir);
    return entries;
}

bool endsWith(const std::string& name, const char* end)
{
    const std::size_t length = std::strlen(end);
    return name.size() >= length && !strcasecmp(name.c_str() + name.size() - length, end);
}

bool isSame(const Entry& entry, const Bytes& data)
{
    if (entry.size != data.size())
        return false;
    std::FILE* file = std::fopen(entry.path.c_str(), "rb");
    if (!file)
        return false;
    Bytes content(data.size());
    const bool read = std::fread(content.data(), 1, content.size(), file) == content.size();
    std::fclose(file);
    return read && content == data;
}

bool contains(const std::vector<Entry>& entries, const Bytes& data)
{
    return std::any_of(entries.begin(), entries.end(), [&data](const Entry& entry) { return !entry.folder && isSame(entry, data); });
}

void addModules(std::vector<Entry>& modules, const std::string& folder, bool games)
{
    for (const auto& entry : list(folder)) {
        if (entry.folder && games && entry.name.size() == 16 && unhex(entry.name).size() == 8)
            addModules(modules, entry.path, false);
        else if (!entry.folder && endsWith(entry.name, ".nso"))
            modules.push_back(entry);
    }
}

/// A plugin gives kaiHEN a folder anywhere on the SD card, with a core.nso, a folder "plugins" or both.
void findModules(std::vector<Entry>& modules, const std::string& folder, int deeper)
{
    for (const auto& entry : list(folder)) {
        if (!entry.folder) {
            if (!strcasecmp(entry.name.c_str(), "core.nso"))
                modules.push_back(entry);
            continue;
        }
        if (!strcasecmp(entry.name.c_str(), "plugins"))
            addModules(modules, entry.path, true);
        if (deeper && strcasecmp(entry.name.c_str(), "Nintendo") && strcasecmp(entry.name.c_str(), "yadt"))
            findModules(modules, entry.path, deeper - 1);
    }
}

const std::vector<Entry>& pluginModules(const std::string& card)
{
    static std::mutex mutex;
    static std::map<std::string, std::vector<Entry>> known; // Looking through the card takes a moment.
    const std::lock_guard<std::mutex> lock(mutex);
    const auto found = known.find(card);
    if (found != known.end())
        return found->second;
    std::vector<Entry>& modules = known[card];
    findModules(modules, card, 3);
    findModules(modules, card + "/kaihen/plugins", 3);
    return modules;
}

} // namespace

AddedModules findAdded(const Nodes& exefs, const std::string& card)
{
    AddedModules added;
    const auto own = list(card + "/kaihen/bin/attach");
    char lowest = '9' + 1; // Of those that are kaiHEN's own. It gives them the first numbers that the game does not use.
    std::map<char, NodePtr> others;
    for (const auto& file : exefs) {
        if (file->isFolder() || file->name().size() != 7 || file->name().compare(0, 6, "subsdk"))
            continue;
        const char number = file->name()[6];
        if (contains(own, file->readAll(0x10000000))) {
            added.names.insert(file->name());
            lowest = std::min(lowest, number);
        } else
            others[number] = file;
    }
    for (const auto& other : others) {
        if (other.first < lowest && !added.names.empty())
            continue; // The game's.
        if (added.names.empty()) {
            if (own.empty())
                added.doubt = card + "/kaihen/bin/attach/subsdk is missing, so modules that kaiHEN added cannot be told from the game's";
            continue;
        }
        if (contains(pluginModules(card), other.second->readAll(0x10000000)))
            added.names.insert(other.second->name());
        else
            added.doubt = other.second->name() + " seems to be from a plugin of kaiHEN. Turn that plugin off";
    }
    return added;
}

std::vector<std::string> patchesFor(const Nodes& exefs, const std::string& card)
{
    std::vector<std::string> ids, patches;
    for (const auto& file : exefs) {
        u8 header[0x60];
        if (file->isFolder() || file->size() < sizeof(header))
            continue;
        file->open()->read(0, header, sizeof(header));
        if (!std::memcmp(header, "NSO", 3))
            ids.push_back(hex(header + 0x40, 0x20));
    }
    for (const auto& set : list(card + "/kaihen/exefs_patches")) {
        if (!set.folder)
            continue;
        for (const auto& patch : list(set.path)) {
            if (!endsWith(patch.name, ".ips") && !endsWith(patch.name, ".ips32"))
                continue;
            // Named after the build ID, perhaps without the zeros at its end.
            const std::string name = patch.name.substr(0, patch.name.rfind('.'));
            for (const auto& id : ids)
                if (!name.empty() && name.size() <= id.size() && !strncasecmp(name.c_str(), id.c_str(), name.size())
                    && id.find_first_not_of('0', name.size()) == std::string::npos)
                    patches.push_back(patch.path);
        }
    }
    return patches;
}

} // namespace yadt
