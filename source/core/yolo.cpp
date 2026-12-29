// SPDX-License-Identifier: GPL-3.0-or-later
#include "yolo.hpp"

#include "http.hpp"
#include "log.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <fstream>

namespace yadt {

static const std::string Done = "DONE\t", Failed = "FAILED\t";

void sortParts(YoloParts& parts)
{
    std::stable_sort(parts.begin(), parts.end(), [](const YoloPart& a, const YoloPart& b) { return a.stage != b.stage ? a.stage < b.stage : a.size < b.size; });
}

u64 sizeOf(const YoloParts& parts)
{
    u64 size = 0;
    for (const auto& part : parts)
        size += part.size;
    return size;
}

std::set<std::string> finishedParts(const std::string& folder)
{
    std::set<std::string> finished;
    std::ifstream report(folder + "/" + YoloDump::Report);
    for (std::string line; std::getline(report, line);)
        if (!line.compare(0, Done.size(), Done))
            finished.insert(line.substr(Done.size(), line.find('\t', Done.size()) - Done.size()));
    return finished;
}

YoloDump::YoloDump(YoloParts parts, std::string folder, CopyOptions options, bool again)
    : parts_(std::move(parts)), folder_(std::move(folder)), options_(std::move(options)), again_(again), job_(std::make_shared<Job>()),
      after_(parts_.empty() ? 0 : sizeOf(parts_) - parts_[0].size)
{
}

void YoloDump::stop()
{
    const std::lock_guard<std::mutex> lock(mutex_);
    stopped_ = true;
    job_->cancel = true;
}

void YoloDump::report(const std::string& line)
{
    logLine("YOLO: " + line);
    // Opened each time, so that it is on the card whatever happens next.
    std::FILE* file = std::fopen((folder_ + "/" + Report).c_str(), "a");
    const bool written = file && std::fputs((line + "\n").c_str(), file) >= 0;
    if ((file && std::fclose(file)) || !written)
        logLine("Cannot write the YOLO report");
}

void YoloDump::run()
{
    std::set<std::string> finished;
    try {
        if (again_) {
            job_->say("Deleting the earlier YOLO dump");
            removeAll(folder_);
        }
        makeFolders(folder_);
        finished = finishedParts(folder_);
    } catch (const std::exception& error) { // The parts will tell, too.
        const std::lock_guard<std::mutex> lock(mutex_);
        problems_.push_back(error.what());
    }
    report("YADT YOLO Dump: " + std::to_string(parts_.size()) + " parts, about " + sizeText(sizeOf(parts_)));
    for (std::size_t i = 0; i < parts_.size() && !stopped_; i++) {
        const auto job = std::make_shared<Job>();
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            job_ = job;
            job->cancel = stopped_.load();
            index_ = i;
            over_ = finished.count(parts_[i].path());
            skipped_ += over_;
            after_ = 0;
            for (std::size_t k = i + 1; k < parts_.size(); k++)
                after_ += finished.count(parts_[k].path()) ? 0 : parts_[k].size;
        }
        if (!over_)
            runPart(parts_[i], job);
    }
    report(stopped_ ? "Ended early, because YADT was closed" : "Finished: " + std::to_string(files_) + " files, " + sizeText(bytes_) + ", " + std::to_string(failed_) + " parts failed");
}

void YoloDump::runPart(const YoloPart& part, const std::shared_ptr<Job>& job)
{
    std::string failure;
    CopyResult result;
    try {
        job->say("Opening");
        const NodePtr node = part.make(*job);
        if (!node)
            throw Error("There is nothing to dump");
        result = copyTo(node, folder_ + "/" + part.folder, options_, *job);
        report(Done + part.path() + "\t" + std::to_string(result.files) + (result.files == 1 ? " file, " : " files, ") + sizeText(result.bytes));
    } catch (const Cancelled&) {
        failure = "Stopped";
    } catch (const std::exception& error) {
        failure = error.what();
    }
    if (!failure.empty()) {
        std::string line = failure;
        std::replace(line.begin(), line.end(), '\n', ' ');
        report(Failed + part.path() + "\t" + line);
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& problem : job->problems()) {
        if (problem != failure)
            problems_.push_back(part.name + ": " + problem);
    }
    if (!failure.empty()) {
        problems_.push_back(part.name + ": " + failure);
        failed_++;
    }
    before_.bytes += job->done + job->checked;
    before_.files += job->filesDone;
    files_ += result.files;
    bytes_ += result.bytes;
    split_ |= result.split;
    over_ = true;
}

YoloDump::Status YoloDump::status() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    Status status;
    status.parts = parts_.size();
    status.part = std::min(index_ + 1, parts_.size());
    if (index_ < parts_.size())
        status.name = parts_[index_].name;
    status.current = job_->current();
    const u64 twice = options_.verify ? 2 : 1; // Everything is read back.
    status.done = before_;
    status.total = { before_.bytes + after_ * twice, before_.files };
    if (!over_ && index_ < parts_.size()) {
        status.done.bytes += job_->done + job_->checked;
        status.done.files += job_->filesDone;
        status.total.bytes += job_->filesTotal ? job_->total + job_->toCheck : parts_[index_].size * twice;
        status.total.files += job_->filesTotal;
    }
    status.failed = failed_;
    status.skipped = skipped_;
    status.files = files_;
    status.bytes = bytes_;
    status.split = split_;
    return status;
}

std::vector<std::string> YoloDump::problems() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return problems_;
}

NodePtr yoloTree(const YoloParts& parts, std::function<void(const std::string&)> problem)
{
    // All of them open would be too much for the console's memory.
    struct Recent {
        std::mutex mutex;
        std::deque<std::pair<std::size_t, Nodes>> parts;
    };
    const auto recent = std::make_shared<Recent>();
    std::vector<std::pair<std::string, Nodes>> groups;
    for (std::size_t i = 0; i < parts.size(); i++) {
        auto group = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == parts[i].folder; });
        if (group == groups.end())
            group = groups.insert(groups.end(), { parts[i].folder, {} });
        group->second.push_back(Node::folder(parts[i].name, [recent, problem, i, name = parts[i].name, make = parts[i].make] {
            const std::lock_guard<std::mutex> lock(recent->mutex);
            for (const auto& part : recent->parts)
                if (part.first == i)
                    return part.second;
            Job job;
            Nodes files;
            try {
                const NodePtr node = make(job);
                if (!node)
                    throw Error("There is nothing to dump");
                files = node->isFolder() ? node->children() : Nodes { node };
            } catch (const std::exception& error) {
                problem(name + ": " + error.what());
                throw Error(error.what());
            }
            for (const auto& text : job.problems())
                problem(name + ": " + text);
            recent->parts.emplace_front(i, files);
            if (recent->parts.size() > 4)
                recent->parts.pop_back();
            return files;
        }, false));
    }
    Nodes folders;
    for (auto& group : groups)
        folders.push_back(Node::folder(group.first, std::move(group.second)));
    return Node::folder("YADT", Nodes { Node::folder(YoloFolder, std::move(folders)) });
}

std::string yoloJson(const YoloParts& parts)
{
    std::string json = "{\"size\":" + std::to_string(sizeOf(parts)) + ",\"parts\":[";
    for (std::size_t i = 0; i < parts.size(); i++)
        json += std::string(i ? "," : "") + "{\"path\":" + jsonText(std::string(YoloFolder) + "/" + parts[i].path()) + ",\"size\":" + std::to_string(parts[i].size) + "}";
    return json + "]}";
}

} // namespace yadt
