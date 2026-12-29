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

static FsStorage open(u32 id)
{
    FsStorage storage;
    check(fsOpenBisStorage(&storage, static_cast<FsBisPartitionId>(id)), "Cannot open the partition");
    return storage;
}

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
        FsStorage storage;
        partition.result = fsOpenBisStorage(&storage, static_cast<FsBisPartitionId>(id));
        if (R_SUCCEEDED(partition.result)) {
            s64 size = 0;
            partition.result = fsStorageGetSize(&storage, &size);
            u8 first[0x200];
            if (R_SUCCEEDED(partition.result) && size >= static_cast<s64>(sizeof(first)))
                partition.result = fsStorageRead(&storage, 0, first, sizeof(first));
            fsStorageClose(&storage);
            partition.size = size;
        } else if (partition.name.empty() || partition.result == NoSuchPartition)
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

NodePtr calibrationFiles()
{
    return fileSystemNode("CalibrationFile", [] {
        FsFileSystem fs;
        check(fsOpenBisFileSystem(&fs, FsBisPartitionId_CalibrationFile, ""), "Cannot open the calibration files");
        return fs;
    });
}

} // namespace yadt::console
