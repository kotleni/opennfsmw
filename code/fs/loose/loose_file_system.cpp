// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <fs/file_system.hpp>
#include <fstream>

namespace nfsmw::fs {
namespace {

class LooseFileSystem final : public IFileSystem {
   public:
    explicit LooseFileSystem(std::filesystem::path root)
        : root_(std::filesystem::absolute(root).lexically_normal()) {
        std::string s = root_.string();
        while (s.size() > 1 && s.back() == '/') s.pop_back();
        root_ = std::filesystem::path(s);
    }

    bool exists(const std::filesystem::path& rel) const override {
        auto p = resolve(rel);
        return p && std::filesystem::exists(*p);
    }

    bool isDirectory(const std::filesystem::path& rel) const override {
        auto p = resolve(rel);
        return p && std::filesystem::is_directory(*p);
    }

    std::vector<std::string> list(const std::filesystem::path& rel) const override {
        std::vector<std::string> names;
        auto p = resolve(rel);
        if (!p || !std::filesystem::is_directory(*p)) return names;
        for (const auto& entry : std::filesystem::directory_iterator(*p))
            names.push_back(entry.path().filename().string());
        std::sort(names.begin(), names.end());
        return names;
    }

    std::optional<std::vector<std::byte>> read(const std::filesystem::path& rel) const override {
        auto p = resolve(rel);
        if (!p || !std::filesystem::is_regular_file(*p)) return std::nullopt;
        std::ifstream in(*p, std::ios::binary);
        if (!in) return std::nullopt;
        std::vector<std::byte> data(static_cast<size_t>(std::filesystem::file_size(*p)));
        if (!data.empty()) {
            in.read(reinterpret_cast<char*>(data.data()),
                    static_cast<std::streamsize>(data.size()));
            if (in.gcount() != static_cast<std::streamsize>(data.size())) return std::nullopt;
        }
        return data;
    }

    std::optional<std::uint64_t> fileSize(const std::filesystem::path& rel) const override {
        auto p = resolve(rel);
        if (!p || !std::filesystem::is_regular_file(*p)) return std::nullopt;
        return std::filesystem::file_size(*p);
    }

    std::filesystem::path root() const override { return root_; }

   private:
    // Lexically normalized join that must stay inside root_.
    std::optional<std::filesystem::path> resolve(const std::filesystem::path& rel) const {
        if (rel.is_absolute()) return std::nullopt;
        std::filesystem::path candidate = (root_ / rel).lexically_normal();
        // Component-wise containment (string prefix checks break on a
        // trailing separator in root_, e.g. absolute(".") keeps one).
        auto ci = candidate.begin();
        for (auto bi = root_.begin(); bi != root_.end(); ++bi, ++ci) {
            if (ci == candidate.end() || *ci != *bi) return std::nullopt;
        }
        return candidate;
    }

    std::filesystem::path root_;
};

}  // namespace

std::unique_ptr<IFileSystem> createLooseFileSystem(std::filesystem::path root) {
    return std::make_unique<LooseFileSystem>(std::move(root));
}

}  // namespace nfsmw::fs
