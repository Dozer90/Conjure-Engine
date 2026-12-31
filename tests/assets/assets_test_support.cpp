#include "assets_test_support.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    constexpr std::array<std::string_view, 2> TEST_EXTENSIONS = {".ta", ".txt"};
    constexpr std::array<std::string_view, 1> FAILING_EXTENSIONS = {".bad"};

    struct parsed_source {
        std::string content = {};
        std::vector<asset_id> dependencies = {};
        std::vector<std::string> dependencyPaths = {};
        std::vector<std::string> subAssets = {};
        std::vector<std::string> sideFiles = {};
        std::vector<std::string> warnings = {};
        bool fail = false;
    };

    parsed_source parse_source(std::string_view text) {
        parsed_source parsed = {};
        for (const std::string_view rawLine : core::str::split_lines(text)) {
            const std::string_view line = core::str::trim(rawLine);
            if (core::str::starts_with(line, "dep-path ")) {
                parsed.dependencyPaths.emplace_back(core::str::trim(line.substr(9)));
            } else if (core::str::starts_with(line, "dep ")) {
                const std::optional<core::uuid> id = core::uuid::parse(core::str::trim(line.substr(4)));
                if (id.has_value()) {
                    parsed.dependencies.push_back(*id);
                }
            } else if (core::str::starts_with(line, "sub ")) {
                parsed.subAssets.emplace_back(core::str::trim(line.substr(4)));
            } else if (core::str::starts_with(line, "side ")) {
                parsed.sideFiles.emplace_back(core::str::trim(line.substr(5)));
            } else if (core::str::starts_with(line, "warn ")) {
                parsed.warnings.emplace_back(core::str::trim(line.substr(5)));
            } else if (line == "fail") {
                parsed.fail = true;
            } else {
                if (!parsed.content.empty()) {
                    parsed.content.push_back('\n');
                }
                parsed.content.append(line);
            }
        }
        return parsed;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Controls and helpers

loader_controls &conjure::assets::testing::controls() noexcept {
    static loader_controls sControls = {};
    return sControls;
}

std::vector<std::byte> conjure::assets::testing::bytes_of(std::string_view text) {
    std::vector<std::byte> bytes(text.size());
    for (usize index = 0; index < text.size(); ++index) {
        bytes[index] = static_cast<std::byte>(text[index]);
    }
    return bytes;
}

std::string conjure::assets::testing::text_of(std::span<const std::byte> bytes) {
    std::string text(bytes.size(), '\0');
    for (usize index = 0; index < bytes.size(); ++index) {
        text[index] = static_cast<char>(bytes[index]);
    }
    return text;
}

cooked_blob conjure::assets::testing::make_test_blob(
  const asset_id &id,
  std::string_view content,
  std::vector<asset_id> dependencies,
  asset_type_id type
) {
    cooked_blob_header header = {};
    header.type = type;
    header.typeVersion = 1;
    header.importerVersion = 1;
    header.sourceHash = 0x1234;
    header.settingsHash = 0x5678;
    header.id = id;
    std::sort(dependencies.begin(), dependencies.end());
    return make_cooked_blob(header, std::move(dependencies), bytes_of(content));
}

void conjure::assets::testing::move_outside_editor(
  core::vfs::file_system &fileSystem,
  std::string_view from,
  std::string_view to
) {
    const std::string_view folder = core::vfs::path_utils::parent(to);
    if (!folder.empty()) {
        CONJURE_REQUIRE_OK(fileSystem.create_directories(folder));
    }
    CONJURE_REQUIRE_OK(fileSystem.rename(meta_path_of(from), meta_path_of(to)));
    CONJURE_REQUIRE_OK(fileSystem.rename(from, to));
}

void conjure::assets::testing::damage_cached_payload(pipeline_fixture &fixture, const asset_id &id) {
    REQUIRE(try_damage_cached_payload(fixture, id));
}

bool conjure::assets::testing::try_damage_cached_payload(pipeline_fixture &fixture, const asset_id &id) {
    const std::string path = fixture.cache().blob_path(id);
    core::result<std::vector<std::byte>> bytes = fixture.fileSystem->read_file(path);
    if (!bytes.has_value() || bytes.value().empty()) {
        return false;
    }
    std::byte &last = bytes.value().back();
    last = static_cast<std::byte>(static_cast<u8>(last) ^ 0x01);
    return fixture.fileSystem->write_file(path, bytes.value()).has_value();
}

void conjure::assets::testing::share_metas(const pipeline_fixture &from, pipeline_fixture &to) {
    // enumerate() runs the callback, so nothing in it may throw: it counts, and the counts are required after.
    u32 found = 0;
    u32 copied = 0;
    CONJURE_REQUIRE_OK(from.fileSystem->enumerate(
      "assets",
      core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
      [&from, &to, &found, &copied](std::string_view path, const core::vfs::file_stat &) {
          if (!is_meta_path(path)) {
              return;
          }
          ++found;
          const core::result<std::vector<std::byte>> bytes = from.fileSystem->read_file(path);
          if (bytes.has_value() && to.fileSystem->write_file(path, bytes.value()).has_value()) {
              ++copied;
          }
      }
    ));
    REQUIRE(found != 0);
    REQUIRE(copied == found);
}

void conjure::assets::testing::copy_outside_editor(
  core::vfs::file_system &fileSystem,
  std::string_view from,
  std::string_view to
) {
    const std::string_view folder = core::vfs::path_utils::parent(to);
    if (!folder.empty()) {
        CONJURE_REQUIRE_OK(fileSystem.create_directories(folder));
    }
    core::result<std::vector<std::byte>> meta = fileSystem.read_file(meta_path_of(from));
    CONJURE_REQUIRE_OK(meta);
    core::result<std::vector<std::byte>> source = fileSystem.read_file(from);
    CONJURE_REQUIRE_OK(source);
    CONJURE_REQUIRE_OK(fileSystem.write_file(meta_path_of(to), meta.value()));
    CONJURE_REQUIRE_OK(fileSystem.write_file(to, source.value()));
}

scripted_file_watcher::scripted_file_watcher() {}

scripted_file_watcher::~scripted_file_watcher() {}

void scripted_file_watcher::queue(file_change_kind kind, std::string_view path) {
    mQueued.push_back(file_change{std::string(path), kind});
}

void scripted_file_watcher::add_root(std::string_view rootPath) {
    static_cast<void>(rootPath);
}

core::result<void> scripted_file_watcher::snapshot() {
    return core::status::success();
}

void scripted_file_watcher::poll(std::vector<file_change> &outChanges) {
    ++mPolls;
    for (file_change &change : mQueued) {
        outChanges.push_back(std::move(change));
    }
    mQueued.clear();
}

asset_id conjure::assets::testing::test_id(u64 index) noexcept {
    return asset_id(0x1000000000000000ull + index, 0x4000000000000000ull | (index * 0x9E3779B97F4A7C15ull));
}

u32 conjure::assets::testing::settle(asset_manager &manager, u32 maxUpdates) {
    u32 updates = 0;
    while (updates < maxUpdates) {
        manager.update();
        ++updates;
        if (manager.stats().pending == 0) {
            break;
        }
    }
    return updates;
}

bool conjure::assets::testing::spin_until(const std::function<bool()> &ready, f64 timeoutSeconds, core::clock &clock) {
    REQUIRE_MESSAGE(static_cast<bool>(ready), "spin_until needs a predicate");
    const f64 deadline = clock.now_seconds() + timeoutSeconds;
    while (!ready()) {
        if (clock.now_seconds() >= deadline) {
            return ready();
        }
        std::this_thread::yield();
    }
    return true;
}

/*===========================================================================*/
/*===========================================================================*/
// parking_source

parking_source::parking_source(parking_controls &controls, park_point point) :
    mControls(&controls),
    mPoint(point) {}

parking_source::~parking_source() {
    if (mControls->callsInProgress.load(std::memory_order_acquire) != 0) {
        mControls->destroyedDuringCall.store(true, std::memory_order_release);
    }
}

bool parking_source::contains(const asset_id &id) const noexcept {
    begin_call(park_point::CONTAINS);
    const bool found = mInner.contains(id);
    end_call(park_point::CONTAINS);
    return found;
}

std::optional<asset_type_id> parking_source::type_of(const asset_id &id) const noexcept {
    return mInner.type_of(id);
}

std::optional<asset_id> parking_source::find_by_path(std::string_view assetPath) const {
    return mInner.find_by_path(assetPath);
}

core::result<cooked_blob> parking_source::read(const asset_id &id) const {
    begin_call(park_point::READ);
    core::result<cooked_blob> blob = mInner.read(id);
    end_call(park_point::READ);
    return blob;
}

void parking_source::begin_call(park_point point) const noexcept {
    if (point != mPoint) {
        return;
    }
    mControls->callsInProgress.fetch_add(1, std::memory_order_acq_rel);
    if (core::jobs::is_main_thread()) {
        return;   // the main thread drives the case: holding it would hang the case
    }
    while (mControls->park.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
}

void parking_source::end_call(park_point point) const noexcept {
    if (point != mPoint) {
        return;
    }
    mControls->callsInProgress.fetch_sub(1, std::memory_order_acq_rel);
}

/*===========================================================================*/
/*===========================================================================*/
// park_release

park_release::park_release(parking_controls &controls) :
    mControls(&controls) {}

park_release::~park_release() {
    mControls->park.store(false, std::memory_order_release);
}

/*===========================================================================*/
/*===========================================================================*/
// probe_file_system

/// <summary>
/// A file of the inner file system that tells its probe what every read asked for.
/// </summary>
class probe_file_system::probed_file final : public core::vfs::file {
    private:
        probe_file_system *mProbe = nullptr;
        std::unique_ptr<core::vfs::file> mInner = nullptr;
        std::string mPath = {};

    public:
        probed_file(probe_file_system &probe, std::unique_ptr<core::vfs::file> inner, std::string path) :
            mProbe(&probe),
            mInner(std::move(inner)),
            mPath(std::move(path)) {
            const std::lock_guard lock(mProbe->mMutex);
            ++mProbe->mOpenReads;
            mProbe->mPeakReads = std::max(mProbe->mPeakReads, mProbe->mOpenReads);
        }

        ~probed_file() override {
            const std::lock_guard lock(mProbe->mMutex);
            --mProbe->mOpenReads;
        }

    public:
        [[nodiscard]] core::result<usize> read_at(u64 offset, std::span<std::byte> out) override {
            mProbe->note_read(mPath, out.size());
            return mInner->read_at(offset, out);
        }

        [[nodiscard]] u64 size() const noexcept override {
            return mInner->size();
        }
};

probe_file_system::probe_file_system(core::vfs::file_system &inner) :
    mInner(&inner) {}

probe_file_system::~probe_file_system() {}

usize probe_file_system::count(operation kind, std::string_view pathPart) const {
    const std::lock_guard lock(mMutex);
    usize matching = 0;
    for (const call &made : mCalls) {
        if (made.kind == kind && made.path.find(pathPart) != std::string::npos) {
            ++matching;
        }
    }
    return matching;
}

usize probe_file_system::largest_read(std::string_view pathPart) const {
    const std::lock_guard lock(mMutex);
    usize largest = 0;
    for (const file_read &read : mReads) {
        if (read.path.find(pathPart) != std::string::npos) {
            largest = std::max(largest, read.bytes);
        }
    }
    return largest;
}

u64 probe_file_system::bytes_read(std::string_view pathPart) const {
    const std::lock_guard lock(mMutex);
    u64 total = 0;
    for (const file_read &read : mReads) {
        if (read.path.find(pathPart) != std::string::npos) {
            total += read.bytes;
        }
    }
    return total;
}

usize probe_file_system::peak_reads() const {
    const std::lock_guard lock(mMutex);
    return mPeakReads;
}

void probe_file_system::reset_counts() {
    const std::lock_guard lock(mMutex);
    mPeakReads = mOpenReads;
    mCalls.clear();
    mReads.clear();
}

void probe_file_system::before_call(operation kind, usize nth, std::function<void()> callback) {
    REQUIRE_MESSAGE(nth > 0, "before_call counts the matching calls from 1");
    REQUIRE_MESSAGE(callback != nullptr, "before_call needs a callback");
    const std::lock_guard lock(mMutex);
    mBefore = before_rule{kind, nth, std::move(callback)};
}

void probe_file_system::fail_call(operation kind, std::string_view pathPart, usize nth) {
    REQUIRE_MESSAGE(nth > 0, "fail_call counts the matching calls from 1");
    const std::lock_guard lock(mMutex);
    mFailures.at(static_cast<usize>(kind)) = failure_rule{.pathPart = std::string(pathPart), .remaining = nth};
}

void probe_file_system::fail_write_halfway(std::string_view pathPart, usize nth) {
    REQUIRE_MESSAGE(nth > 0, "fail_write_halfway counts the matching calls from 1");
    const std::lock_guard lock(mMutex);
    mFailures.at(static_cast<usize>(operation::WRITE_FILE)) =
      failure_rule{.pathPart = std::string(pathPart), .remaining = nth, .leavesHalf = true};
}

void probe_file_system::clear_failures() {
    const std::lock_guard lock(mMutex);
    mFailures = {};
}

void probe_file_system::show_as(std::string_view innerPath, std::string_view shownPath) {
    const std::lock_guard lock(mMutex);
    mShown.push_back(shown_file{std::string(innerPath), std::string(shownPath)});
}

core::result<std::vector<std::byte>> probe_file_system::read_file(std::string_view path) {
    CONJURE_TRY(admit(operation::READ_FILE, path));
    return mInner->read_file(inner_path(path));
}

core::result<std::string> probe_file_system::read_text_file(std::string_view path) {
    return mInner->read_text_file(path);
}

core::result<void> probe_file_system::write_file(std::string_view path, std::span<const std::byte> data) {
    bool leavesHalf = false;
    core::result<void> admitted = admit(operation::WRITE_FILE, path, &leavesHalf);
    if (!admitted.has_value()) {
        if (leavesHalf) {
            CONJURE_REQUIRE_OK(mInner->write_file(path, data.first(data.size() / 2)));
        }
        return admitted;
    }
    return mInner->write_file(path, data);
}

core::result<void> probe_file_system::write_file_atomic(std::string_view path, std::span<const std::byte> data) {
    CONJURE_TRY(admit(operation::WRITE_FILE_ATOMIC, path));
    return mInner->write_file_atomic(path, data);
}

core::result<core::vfs::file_stat> probe_file_system::stat(std::string_view path) {
    return mInner->stat(inner_path(path));
}

bool probe_file_system::exists(std::string_view path) {
    return mInner->exists(inner_path(path));
}

core::result<void> probe_file_system::enumerate(
  std::string_view directory,
  core::vfs::enumerate_flags flags,
  const core::vfs::enumerate_callback &callback
) {
    std::vector<shown_file> shown = {};
    {
        const std::lock_guard lock(mMutex);
        shown = mShown;
    }
    if (shown.empty()) {
        return mInner->enumerate(directory, flags, callback);
    }
    // Entries are listed in path order, so one with another name is put where that name belongs.
    std::vector<std::pair<std::string, core::vfs::file_stat>> entries = {};
    CONJURE_TRY(mInner->enumerate(directory, flags, [&](std::string_view path, const core::vfs::file_stat &stat) {
        const auto renamed = std::find_if(shown.begin(), shown.end(), [path](const shown_file &file) {
            return file.innerPath == path;
        });
        entries.emplace_back(renamed != shown.end() ? renamed->shownPath : std::string(path), stat);
    }));
    std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
        return left.first < right.first;
    });
    for (const auto &[path, stat] : entries) {
        callback(path, stat);
    }
    return core::status::success();
}

core::result<void> probe_file_system::rename(std::string_view from, std::string_view to) {
    CONJURE_TRY(admit(operation::RENAME, to));
    return mInner->rename(from, to);
}

core::result<void> probe_file_system::remove(std::string_view path) {
    CONJURE_TRY(admit(operation::REMOVE, path));
    return mInner->remove(path);
}

core::result<void> probe_file_system::remove_all(std::string_view path) {
    return mInner->remove_all(path);
}

core::result<void> probe_file_system::create_directories(std::string_view path) {
    return mInner->create_directories(path);
}

core::result<std::unique_ptr<core::vfs::file>> probe_file_system::open_read(std::string_view path) {
    CONJURE_TRY(admit(operation::OPEN_READ, path));
    core::result<std::unique_ptr<core::vfs::file>> opened = mInner->open_read(inner_path(path));
    if (!opened.has_value()) {
        return opened;
    }
    std::unique_ptr<core::vfs::file> probed =
      std::make_unique<probed_file>(*this, std::move(opened).value(), std::string(path));
    return probed;
}

bool probe_file_system::is_read_only() const noexcept {
    return mInner->is_read_only();
}

core::result<void> probe_file_system::admit(operation kind, std::string_view path, bool *leavesHalf) {
    std::unique_lock lock(mMutex);
    mCalls.push_back(call{.kind = kind, .path = std::string(path)});
    if (mBefore.kind == kind && mBefore.remaining > 0) {
        --mBefore.remaining;
        if (mBefore.remaining == 0) {
            const auto callback = std::move(mBefore.callback);
            lock.unlock();
            callback();
            lock.lock();
        }
    }

    failure_rule &rule = mFailures.at(static_cast<usize>(kind));
    if (rule.remaining == 0 || path.find(rule.pathPart) == std::string_view::npos) {
        return core::status::success();
    }
    --rule.remaining;
    if (rule.remaining > 0) {
        return core::status::success();
    }
    if (leavesHalf != nullptr) {
        *leavesHalf = rule.leavesHalf;
    }
    rule.leavesHalf = false;
    return core::error(core::error_code::IO_FAILURE, std::format("the probe file system refused '{}'", path));
}

std::string probe_file_system::inner_path(std::string_view path) const {
    const std::lock_guard lock(mMutex);
    for (const shown_file &file : mShown) {
        if (file.shownPath == path) {
            return file.innerPath;
        }
    }
    return std::string(path);
}

void probe_file_system::note_read(std::string_view path, usize bytes) {
    const std::lock_guard lock(mMutex);
    mReads.push_back(file_read{.path = std::string(path), .bytes = bytes});
}

/*===========================================================================*/
/*===========================================================================*/
// test_importer

test_importer::test_importer(u32 version) :
    mVersion(version) {}

test_importer::~test_importer() {}

std::string_view test_importer::id() const noexcept {
    return ID;
}

u32 test_importer::version() const noexcept {
    return mVersion;
}

std::span<const std::string_view> test_importer::extensions() const noexcept {
    return TEST_EXTENSIONS;
}

core::json::document test_importer::default_settings() const {
    return core::json::object({{"upper", false}});
}

core::result<import_output> test_importer::import(import_context &context) const {
    const parsed_source parsed = parse_source(text_of(context.source_bytes()));
    if (parsed.fail) {
        return core::error(core::error_code::INVALID_ARGUMENT, "source asked to fail");
    }
    for (const std::string &warning : parsed.warnings) {
        context.add_warning(warning);
    }

    std::string content = parsed.content;
    if (context.settings()["upper"].as_bool(false)) {
        core::str::to_upper_in_place(content);
    }
    for (const std::string &sideFile : parsed.sideFiles) {
        core::result<std::vector<std::byte>> side = context.read_side_file(sideFile);
        if (!side.has_value()) {
            return side.get_error();
        }
        content.append("|");
        content.append(text_of(side.value()));
    }

    std::vector<asset_id> dependencies = parsed.dependencies;
    for (const std::string &path : parsed.dependencyPaths) {
        const std::optional<asset_id> found = context.find_asset_by_path(path);
        if (!found.has_value()) {
            return core::error(core::error_code::NOT_FOUND, std::format("dependency path '{}' is unknown", path));
        }
        dependencies.push_back(*found);
    }
    std::sort(dependencies.begin(), dependencies.end());
    dependencies.erase(std::unique(dependencies.begin(), dependencies.end()), dependencies.end());

    import_output output = {};
    imported_asset primary = {};
    primary.type = asset_type_traits<test_asset>::id();
    primary.displayName = std::string(core::vfs::path_utils::stem(context.source_path()));
    primary.dependencies = dependencies;
    primary.payload = bytes_of(content);
    output.assets.push_back(std::move(primary));

    for (const std::string &name : parsed.subAssets) {
        imported_asset sub = {};
        sub.subPath = name;
        sub.displayName = name;
        sub.type = asset_type_traits<test_asset>::id();
        sub.payload = bytes_of(name + ":" + content);
        static_cast<void>(context.sub_asset_id(name));
        output.assets.push_back(std::move(sub));
    }
    return output;
}

/*===========================================================================*/
/*===========================================================================*/
// failing_importer

failing_importer::failing_importer() {}

failing_importer::~failing_importer() {}

std::string_view failing_importer::id() const noexcept {
    return ID;
}

u32 failing_importer::version() const noexcept {
    return 1;
}

std::span<const std::string_view> failing_importer::extensions() const noexcept {
    return FAILING_EXTENSIONS;
}

core::result<import_output> failing_importer::import(import_context &context) const {
    return core::error(core::error_code::UNKNOWN, std::format("failing importer refused '{}'", context.source_path()));
}

/*===========================================================================*/
/*===========================================================================*/
// Loaders

test_loader::test_loader() {}

test_loader::~test_loader() {}

core::result<test_asset> test_loader::load_cpu_typed(
  const load_context &context,
  std::span<const std::byte> payloadBytes
) const {
    controls().loadCpuCalls.fetch_add(1, std::memory_order_relaxed);
    while (controls().blockLoadCpu.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    if (controls().failLoadCpu.load(std::memory_order_acquire)) {
        return core::error(core::error_code::UNKNOWN, "load_cpu asked to fail");
    }
    test_asset asset = {};
    asset.content = text_of(payloadBytes);
    asset.dependencies.assign(context.dependencies.begin(), context.dependencies.end());
    return asset;
}

core::result<test_asset> test_loader::finalise_typed(const finalise_context &context, test_asset &&intermediate) const {
    controls().finaliseCalls.fetch_add(1, std::memory_order_relaxed);
    if (controls().failFinalise.load(std::memory_order_acquire)) {
        return core::make_error(assets_error::FINALISE_FAILED, "finalise asked to fail");
    }
    test_asset finished = std::move(intermediate);
    finished.finaliseCount = 1;
    for (const asset_handle &dependency : context.dependencies) {
        if (!dependency.is_terminal()) {
            return core::make_error(assets_error::FINALISE_FAILED, "a dependency was not terminal");
        }
        const test_asset *held =
          dependency.type() == asset_type_traits<test_asset>::id() ? dependency.get<test_asset>() : nullptr;
        if (held != nullptr && held->content == UNHOLDABLE_CONTENT) {
            return core::make_error(assets_error::FINALISE_FAILED, "a dependency cannot be held");
        }
    }
    return finished;
}

std::optional<test_asset> test_loader::create_fallback_typed() const {
    test_asset fallback = {};
    fallback.content = "fallback";
    return fallback;
}

other_loader::other_loader() {}

other_loader::~other_loader() {}

core::result<other_asset> other_loader::load_cpu_typed(
  const load_context &,
  std::span<const std::byte> payloadBytes
) const {
    other_asset asset = {};
    asset.content = text_of(payloadBytes);
    return asset;
}

core::result<other_asset> other_loader::finalise_typed(const finalise_context &, other_asset &&intermediate) const {
    return std::move(intermediate);
}

counted_loader::counted_loader() {}

counted_loader::~counted_loader() {}

core::result<counted_asset> counted_loader::load_cpu_typed(
  const load_context &,
  std::span<const std::byte> payloadBytes
) const {
    return counted_asset(text_of(payloadBytes));
}

core::result<counted_asset> counted_loader::finalise_typed(
  const finalise_context &,
  counted_asset &&intermediate
) const {
    return std::move(intermediate);
}

void conjure::assets::testing::register_test_types(asset_type_registry &types, asset_type_flags testAssetFlags) {
    CONJURE_REQUIRE_OK(
      types.register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1, testAssetFlags))
    );
    CONJURE_REQUIRE_OK(types.register_type(make_asset_type_desc<other_asset>(std::make_unique<other_loader>(), 1)));
    CONJURE_REQUIRE_OK(types.register_type(make_asset_type_desc<counted_asset>(std::make_unique<counted_loader>(), 1)));
}

/*===========================================================================*/
/*===========================================================================*/
// pipeline_fixture

pipeline_fixture::pipeline_fixture(u32 workerCount, asset_type_flags testAssetFlags) {
    start(*fileSystem, workerCount, testAssetFlags);
}

pipeline_fixture::pipeline_fixture(probed_database_tag, u32 workerCount, asset_type_flags testAssetFlags) {
    start(probe, workerCount, testAssetFlags);
}

pipeline_fixture::pipeline_fixture(
  core::vfs::file_system &ownFileSystem,
  u32 workerCount,
  asset_type_flags testAssetFlags
) {
    start(ownFileSystem, workerCount, testAssetFlags);
}

pipeline_fixture::~pipeline_fixture() {
    controls().blockLoadCpu = false;   // an early assertion can leave a worker parked while shutdown waits
    if (manager != nullptr) {
        manager->shutdown();
    }
    manager.reset();
    database.reset();
    jobs.stop();
}

std::string pipeline_fixture::write_source(std::string_view relativePath, std::string_view text) {
    const std::string filePath = std::string("assets/") + std::string(relativePath);
    CONJURE_REQUIRE_OK(fileSystem->write_file(filePath, bytes_of(text)));
    return std::string("assets://") + std::string(relativePath);
}

void pipeline_fixture::scan_and_import() {
    CONJURE_REQUIRE_OK(database->scan());
    CONJURE_REQUIRE_OK(database->import_stale(jobs));
}

asset_id pipeline_fixture::id_of(std::string_view relativePath) const {
    const std::optional<asset_id> found = database->find_by_path(std::string("assets://") + std::string(relativePath));
    REQUIRE_MESSAGE(found.has_value(), "unknown source ", std::string(relativePath));
    return *found;
}

void pipeline_fixture::start(
  core::vfs::file_system &databaseFileSystem,
  u32 workerCount,
  asset_type_flags testAssetFlags
) {
    controls().failLoadCpu = false;
    controls().failFinalise = false;
    controls().blockLoadCpu = false;
    controls().loadCpuCalls = 0;
    controls().finaliseCalls = 0;

    core::jobs::job_system_desc jobsDesc = {};
    jobsDesc.workerCount = workerCount;
    CONJURE_REQUIRE_OK(jobs.start(jobsDesc));

    CONJURE_REQUIRE_OK(importers.register_importer(std::make_unique<test_importer>()));
    CONJURE_REQUIRE_OK(importers.register_importer(std::make_unique<failing_importer>()));

    // The manager owns the type registry; the database reads it.
    asset_manager_desc desc = {};
    desc.jobs = &jobs;
    manager = std::make_unique<asset_manager>(std::move(desc));
    register_test_types(manager->types(), testAssetFlags);

    database = std::make_unique<asset_database>(databaseFileSystem, importers, manager->types(), &jobs);
    CONJURE_REQUIRE_OK(database->add_mount("assets", "assets"));
    CONJURE_REQUIRE_OK(database->add_mount("engine", "engine"));
    CONJURE_REQUIRE_OK(databaseFileSystem.create_directories("assets"));
    CONJURE_REQUIRE_OK(database->open(".conjure/cache", "test"));
    manager->swap_source(std::make_unique<cache_asset_source>(*database->cache(), *database));
}
