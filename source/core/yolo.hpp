// SPDX-License-Identifier: GPL-3.0-or-later
//
// The YOLO Dump: everything that YADT can dump, one part after another.
#pragma once

#include "output.hpp"
#include "progress.hpp"

#include <set>

namespace yadt {

/// One dump of the many, such as a game or a partition.
struct YoloPart {
    std::string folder, name;
    int stage = 0;  ///< Those of a lower stage come first.
    u64 size = 0;   ///< About.
    std::function<NodePtr(Job&)> make;
    std::string path() const { return folder + "/" + name; }
};
using YoloParts = std::vector<YoloPart>;

/// By stage, and the small ones first: it can fail at any point, and then the most is there.
void sortParts(YoloParts& parts);
u64 sizeOf(const YoloParts& parts);

/// The parts that an earlier YOLO dump in this folder has completed.
std::set<std::string> finishedParts(const std::string& folder);

/// Writes all parts to the SD card. A part that fails or does not fit is noted, and the next one
/// follows. "YOLO report.txt" in the folder says what became of each.
class YoloDump {
public:
    static constexpr const char* Report = "YOLO report.txt";

    /// Parts that `finishedParts` names are left out, unless `again`: then the folder is emptied first.
    YoloDump(YoloParts parts, std::string folder, CopyOptions options, bool again);
    /// Takes hours; call it in a thread of its own. Throws nothing.
    void run();
    /// Only for the end of the app.
    void stop();

    struct Status {
        std::size_t part = 0, parts = 0; ///< `part` counts from 1.
        std::string name, current;
        Progress::Work done, total;
        std::size_t failed = 0;          ///< Parts of which nothing was saved.
        std::size_t skipped = 0;         ///< Parts that were there already.
        u64 files = 0, bytes = 0;        ///< What is on the card.
        bool split = false;
        /// Different whenever anything has moved.
        std::string mark() const { return std::to_string(part) + current + std::to_string(done.bytes) + " " + std::to_string(done.files); }
    };
    Status status() const;
    std::vector<std::string> problems() const;

private:
    void runPart(const YoloPart& part, const std::shared_ptr<Job>& job);
    void report(const std::string& line);
    const YoloParts parts_;
    const std::string folder_;
    const CopyOptions options_;
    const bool again_;
    std::atomic<bool> stopped_ { false };
    mutable std::mutex mutex_;
    std::shared_ptr<Job> job_;
    std::size_t index_ = 0, failed_ = 0, skipped_ = 0;
    bool over_ = false;     ///< The part at `index_` is over, and `job_` is counted in `before_`.
    Progress::Work before_; ///< Of the parts that are over.
    u64 after_ = 0;         ///< About how many bytes come after this part.
    u64 files_ = 0, bytes_ = 0;
    bool split_ = false;
    std::vector<std::string> problems_;
};

/// All parts as folders for the PC, each opened only when somebody looks into it. `problem` hears
/// what cannot be read, perhaps several times.
NodePtr yoloTree(const YoloParts& parts, std::function<void(const std::string&)> problem);
constexpr const char* YoloFolder = "YOLO Dump";
/// The same as a list for yadt.py, in the order in which to fetch them.
std::string yoloJson(const YoloParts& parts);

} // namespace yadt
