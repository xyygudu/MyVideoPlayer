#include "transcoder/transcode_output.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

extern "C" {
#include <libavformat/avformat.h>
}
#include <spdlog/spdlog.h>

namespace mvp {
namespace fs = std::filesystem;
namespace {

fs::path LocalPath(const std::string& url) {
    const char* protocol = avio_find_protocol_name(url.c_str());
    if (!protocol || std::strcmp(protocol, "file") != 0) {
        return {};
    }
    std::string path = url.compare(0, 5, "file:") == 0 ? url.substr(5) : url;
#ifdef _WIN32
    // file:///D:/... is a drive path, unlike file://server/share/...
    if (path.size() > 4 && path.compare(0, 3, "///") == 0 && path[4] == ':') {
        path.erase(0, 3);
    }
#endif
    return path.empty() ? fs::path{} : fs::absolute(fs::u8path(path));
}

void RemoveOwned(const fs::path& path) {
    if (path.empty()) return;
    std::error_code ec;
    fs::remove(path, ec);
    if (ec) {
        SPDLOG_WARN("Transcoder: cannot clean up '{}': {}", path.u8string(), ec.message());
    }
}

// Never fall back to delete + rename or copy across volumes.
bool MoveIntoPlace(const fs::path& from, const fs::path& to, bool replace, std::error_code& ec) {
#ifdef _WIN32
    if (!MoveFileExW(from.c_str(), to.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0)) {
        ec = std::error_code(GetLastError(), std::system_category());
    }
#else
    if (replace) {
        fs::rename(from, to, ec);
    } else {
        // link(2) creates the destination atomically only if it doesn't exist.
        // The transaction destructor unlinks the staging name.
        fs::create_hard_link(from, to, ec);
    }
#endif
    return !ec;
}

}  // namespace

TranscodeOutput::~TranscodeOutput() {
    RemoveOwned(staged_);
    RemoveOwned(staging_dir_);  // Never recursively remove unrelated files.
}

std::optional<TranscodeOutput::FileId> TranscodeOutput::Identity(const fs::path& path) {
#ifdef _WIN32
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return std::nullopt;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(file, &info) != FALSE;
    CloseHandle(file);
    if (!ok) return std::nullopt;
    return FileId{info.dwVolumeSerialNumber,
                  (uint64_t{info.nFileIndexHigh} << 32) | info.nFileIndexLow};
#else
    struct stat info{};
    if (stat(path.c_str(), &info) != 0) return std::nullopt;
    return FileId{static_cast<uint64_t>(info.st_dev), static_cast<uint64_t>(info.st_ino)};
#endif
}

bool TranscodeOutput::SafeToReplace() const {
    std::error_code ec;
    if (!source_.empty() && (fs::equivalent(source_, target_, ec) || ec)) {
        SPDLOG_ERROR("Transcoder: input and output refer to the same file or cannot be distinguished");
        return false;
    }
    const auto current = Identity(target_);
    if (!current || !original_ || current->volume != original_->volume ||
        current->index != original_->index) {
        SPDLOG_ERROR("Transcoder: destination changed or is inaccessible: '{}'", target_.u8string());
        return false;
    }
    return true;
}

bool TranscodeOutput::Check(const std::string& input, const std::string& output) try {
    if (input.empty() || output.empty() || input.find('\0') != std::string::npos ||
        output.find('\0') != std::string::npos) {
        return false;
    }
    write_path_ = output;
    source_ = LocalPath(input);
    target_ = LocalPath(output);
    if (target_.empty()) return true;  // Leave protocol URLs to FFmpeg.

    const auto status = fs::symlink_status(target_);
    if (!fs::exists(status)) return true;
    // Replacing a symbolic link would change the link instead of its target.
    if (!fs::is_regular_file(status)) {
        SPDLOG_ERROR("Transcoder: destination is not a regular file: '{}'", output);
        return false;
    }
    original_ = Identity(target_);
    return SafeToReplace();
} catch (const std::system_error& e) {
    SPDLOG_ERROR("Transcoder: checking output '{}': {}", output, e.what());
    return false;
}

bool TranscodeOutput::Stage() {
    if (target_.empty()) return true;
    const auto* format = av_guess_format(nullptr, write_path_.c_str(), nullptr);
    if (!format) {
        SPDLOG_ERROR("Transcoder: unknown output format for '{}'", write_path_);
        return false;
    }
    if (format->flags & (AVFMT_NOFILE | AVFMT_NEEDNUMBER)) {
        return true;  // A multi-file muxer manages its own paths.
    }

    // Exclusively reserve a directory, not a name that avio_open could truncate
    // after another run had claimed it. Preserve the suffix for caps negotiation.
    static std::atomic<uint64_t> next{static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count())};
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto dir = target_.parent_path() / (".mvp-" + std::to_string(next++));
        std::error_code ec;
        if (fs::create_directory(dir, ec)) {
            staging_dir_ = dir;
            staged_ = dir / "media";
            staged_ += target_.extension();
            write_path_ = staged_.u8string();
            return true;
        }
        if (ec && ec != std::errc::file_exists) {
            SPDLOG_ERROR("Transcoder: cannot stage '{}': {}", write_path_, ec.message());
            return false;
        }
    }
    SPDLOG_ERROR("Transcoder: cannot reserve a staging directory for '{}'", write_path_);
    return false;
}

bool TranscodeOutput::Publish(bool partial) {
    if (staged_.empty()) return true;
    if (partial && original_) return true;  // Discard the partial, keep the old file.
    if (original_ && !SafeToReplace()) return false;
    std::error_code ec;
    if (MoveIntoPlace(staged_, target_, original_.has_value(), ec)) return true;
    if (partial && ec == std::errc::file_exists) return true;
    SPDLOG_ERROR("Transcoder: publishing '{}' failed: {}", target_.u8string(), ec.message());
    return false;
}

}  // namespace mvp
