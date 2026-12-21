// The editor's FileWatch (TW5, docs/TeamWorkflow.md#outside-changes): an unchanged file isn't
// reported, nor one touched without a change in content; a changed, deleted or same-size
// replaced file is; a forgotten one isn't.
#include "FileWatch.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

void write(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

// Moves the file's time forward, as a later save would (some file systems keep coarse times).
void later(const fs::path& path, int seconds) {
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(seconds));
}

}   // namespace

int main() {
    const fs::path folder = fs::temp_directory_path() / "shockwave-file-watch-test";
    fs::remove_all(folder);
    fs::create_directories(folder);
    const fs::path file = folder / "factory.swscene";
    write(file, "shockwave_scene 2\nentity \"Crate\"\nend\n");

    editor::FileWatch watch;
    watch.remember(file);
    using Change = editor::FileWatch::Change;
    check(watch.watching(file), "a remembered file is watched");
    check(watch.changed(file) == Change::None, "an unchanged file isn't reported");

    later(file, 5);
    check(watch.changed(file) == Change::None, "a file touched without a change in content isn't reported");
    check(watch.changed(file) == Change::None, "nor next time");

    write(file, "shockwave_scene 2\nentity \"Crate\"\nend\nentity \"Light\"\nend\n");
    later(file, 10);
    check(watch.changed(file) == Change::Modified, "a changed file is reported");
    watch.remember(file);
    check(watch.changed(file) == Change::None, "remembering it again accepts the change");

    const auto size = fs::file_size(file);
    write(file, "shockwave_scene 2\nentity \"Crane\"\nend\nentity \"Light\"\nend\n");   // same size
    later(file, 15);
    check(
        fs::file_size(file) == size && watch.changed(file) == Change::Modified,
        "a file replaced by one of the same size is reported");
    check(watch.changes().size() == 1, "changes() lists it");

    watch.remember(file);
    fs::remove(file);
    check(watch.changed(file) == Change::Deleted, "a deleted file is reported");
    watch.remember(file);
    check(watch.changed(file) == Change::None, "remembered as missing, it isn't reported again");
    write(file, "shockwave_scene 2\n");
    check(watch.changed(file) == Change::Modified, "a file that comes back is reported");

    watch.forget(file);
    check(!watch.watching(file) && watch.changed(file) == Change::None, "a forgotten file isn't reported");

    fs::remove_all(folder);
    std::printf("%s\n", failures ? "file_watch: FAILED" : "file_watch: ok");
    return failures ? 1 : 0;
}
