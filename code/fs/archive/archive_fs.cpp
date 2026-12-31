// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <fs/archive.hpp>
#include <set>
#include <unordered_map>
#include <utility>

namespace nfsmw::fs {
namespace {

std::string normalize(const std::filesystem::path& rel) {
    std::string s = rel.generic_string();
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    if (s == ".") return "";
    return s;
}

class ArchiveFileSystem final : public IFileSystem {
   public:
    ArchiveFileSystem(std::unique_ptr<IArchive> archive, std::filesystem::path root)
        : archive_(std::move(archive)), root_(std::move(root)) {
        for (size_t i = 0; i < archive_->entries().size(); ++i)
            byName_[archive_->entries()[i].name] = i;
    }

    bool exists(const std::filesystem::path& rel) const override {
        std::string name = normalize(rel);
        return name.empty() || byName_.count(name) || isDirectory(rel);
    }

    bool isDirectory(const std::filesystem::path& rel) const override {
        std::string name = normalize(rel);
        if (name.empty()) return true;
        std::string prefix = name + "/";
        for (const auto& entry : archive_->entries())
            if (entry.name.rfind(prefix, 0) == 0) return true;
        return false;
    }

    std::vector<std::string> list(const std::filesystem::path& rel) const override {
        std::string name = normalize(rel);
        std::string prefix = name.empty() ? "" : name + "/";
        std::set<std::string> children;
        for (const auto& entry : archive_->entries()) {
            if (entry.name.rfind(prefix, 0) != 0) continue;
            std::string rest = entry.name.substr(prefix.size());
            children.insert(rest.substr(0, rest.find('/')));
        }
        return {children.begin(), children.end()};
    }

    std::optional<std::vector<std::byte>> read(const std::filesystem::path& rel) const override {
        auto it = byName_.find(normalize(rel));
        if (it == byName_.end()) return std::nullopt;
        return archive_->read(it->second);
    }

    std::optional<std::uint64_t> fileSize(const std::filesystem::path& rel) const override {
        auto it = byName_.find(normalize(rel));
        if (it == byName_.end()) return std::nullopt;
        return archive_->entries()[it->second].size;
    }

    std::filesystem::path root() const override { return root_; }

   private:
    std::unique_ptr<IArchive> archive_;
    std::filesystem::path root_;
    std::unordered_map<std::string, size_t> byName_;
};

}  // namespace

std::unique_ptr<IFileSystem> createArchiveFileSystem(std::unique_ptr<IArchive> archive,
                                                     std::filesystem::path root) {
    return std::make_unique<ArchiveFileSystem>(std::move(archive), std::move(root));
}

}  // namespace nfsmw::fs
