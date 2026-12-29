// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which partitions a Switch 2 has and how they answer is known from cheeky-nands
// (https://github.com/aveao/cheeky-nands), Copyright (c) 2026 ave, MIT License: see
// licenses/cheeky-nands.txt.
#include "nand.hpp"

#include "readers.hpp"

namespace yadt::console {

static const struct {
    u32 id;
    const char* name;
} names[] = {
    { 0, "BootPartition1Root" }, { 10, "BootPartition2Root" }, { 20, "UserDataRoot" }, { 21, "BootConfigAndPackage2Part1" },
    { 22, "BootConfigAndPackage2Part2" }, { 23, "BootConfigAndPackage2Part3" }, { 24, "BootConfigAndPackage2Part4" },
    { 25, "BootConfigAndPackage2Part5" }, { 26, "BootConfigAndPackage2Part6" }, { 27, "CalibrationBinary" }, { 28, "CalibrationFile" },
    { 29, "SafeMode" }, { 30, "User" }, { 31, "System" }, { 32, "SystemProperEncryption" }, { 33, "SystemProperPartition" },
    { 34, "SignedSystemPartitionOnSafeMode" }, { 35, "DeviceTreeBlob" }, { 36, "System0" }, { 39, "Switch2Unidentified39" },
};
constexpr Result NoSuchPartition = 0x2ee202;

/// OpenBisStorage
static OpenedData open(u32 id) { return openWith<OpenedData>(12, id, "Cannot open the partition"); }

std::vector<Partition> findPartitions(const Job& job)
{
    std::vector<Partition> partitions;
    for (u32 id = 0; id < 256; id++) {
        job.check();
        Partition partition;
        partition.id = id;
        for (const auto& known : names)
            if (known.id == id)
                partition.name = known.name;
        bool opened = false;
        try {
            OpenedData data = open(id);
            opened = true;
            s64 size = 0;
            partition.result = fsStorageGetSize(data.get(), &size);
            u8 first[0x200];
            if (R_SUCCEEDED(partition.result) && size >= static_cast<s64>(sizeof(first)))
                partition.result = fsStorageRead(data.get(), 0, first, sizeof(first));
            partition.size = size;
        } catch (const Error& error) {
            partition.result = error.code;
        }
        if (!opened && (partition.name.empty() || partition.result == NoSuchPartition))
            continue; // This console does not have it.
        if (partition.name.empty())
            partition.name = "Partition" + std::to_string(id);
        if (R_SUCCEEDED(partition.result))
            partition.image = Node::file(partition.name + ".bin", partition.size, [id] { return std::make_unique<StorageReader>(open(id)); });
        partitions.push_back(std::move(partition));
    }
    return partitions;
}

bool isWholeStorage(u32 id) { return id == 0 || id == 10 || id == 20; }

bool isUnique(u32 id) { return id == 27 || id == 28 || isWholeStorage(id); }

static FilePartition openFilePartition(u32 id)
{
    FilePartition partition;
    partition.id = id;
    for (const auto& known : names)
        if (known.id == id)
            partition.name = known.name;
    const NodePtr files = fileSystemNode(partition.name + " files", [id] {
        const char path[FS_MAX_PATH] = {};
        return openWith<OpenedFiles>(11, id, "Cannot open the partition's files", path); // OpenBisFileSystem
    });
    try {
        files->children();
        partition.files = files;
    } catch (const Error& error) {
        partition.result = error.code;
        partition.problem = partition.name + ": " + error.what();
    }
    return partition;
}

std::vector<FilePartition> findFilePartitions()
{
    // The others hold no files, or the same as one of these.
    std::vector<FilePartition> partitions;
    for (const u32 id : { 28, 29, 30, 31, 36, 39 }) {
        FilePartition partition = openFilePartition(id);
        if (partition.files || partition.result != NoSuchPartition) // Else this console does not have it.
            partitions.push_back(std::move(partition));
    }
    return partitions;
}

NodePtr nandFiles(Job& job, int only)
{
    job.say("Opening the NAND");
    if (only >= 0) {
        const FilePartition partition = openFilePartition(only);
        if (!partition.files)
            throw Error(partition.problem, partition.result);
        return partition.files;
    }
    Nodes folders;
    for (const auto& partition : findFilePartitions())
        if (partition.files)
            folders.push_back(partition.files);
        else
            job.problem(partition.problem);
    if (folders.empty())
        throw Error("No partition gives out its files");
    return Node::folder("NAND, decrypted", std::move(folders));
}

} // namespace yadt::console
