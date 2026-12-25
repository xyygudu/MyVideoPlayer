#ifndef MVP_TRANSCODER_TRANSCODE_OUTPUT_H_
#define MVP_TRANSCODER_TRANSCODE_OUTPUT_H_

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace mvp {

/// One run's output transaction. Only local, single-file muxers are staged.
/// The muxer must close its handle before publication or destruction.
class TranscodeOutput {
  public:
    TranscodeOutput() = default;
    ~TranscodeOutput();
    TranscodeOutput(const TranscodeOutput&) = delete;
    TranscodeOutput& operator=(const TranscodeOutput&) = delete;

    bool Check(const std::string& input, const std::string& output);
    bool Stage();
    const std::string& WritePath() const { return write_path_; }
    /// A partial file may only create a new destination, never replace one.
    bool Publish(bool partial);

  private:
    struct FileId {
        uint64_t volume;
        uint64_t index;
    };
    static std::optional<FileId> Identity(const std::filesystem::path& path);
    bool SafeToReplace() const;

    std::filesystem::path source_;
    std::filesystem::path target_;
    std::optional<FileId> original_;
    std::filesystem::path staging_dir_;
    std::filesystem::path staged_;
    std::string write_path_;
};

}  // namespace mvp

#endif  // MVP_TRANSCODER_TRANSCODE_OUTPUT_H_
