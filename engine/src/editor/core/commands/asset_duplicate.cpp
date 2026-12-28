#include "editor/core/commands/asset_duplicate.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/clock.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <memory>
#include <utility>

namespace conjure::editor::duplicating {

    namespace {

        namespace vfs = core::vfs;
        using moving::native;

        // Bound both the bytes and the directory work of a frame. The editor remains
        // available while the sources are being copied. No live name exists until commit.
        class copy_task final : public frame_task {
            private:
                static constexpr usize BYTES_PER_FRAME = 2 * 1024 * 1024;
                static constexpr usize ENTRIES_PER_FRAME = 64;
                plan mWork = {};
                async_reply mReply = {};
                std::shared_ptr<std::string> mProgress = {};
                f64 mStart = 0.0;
                usize mIndex = 0;
                u64 mCopied = 0;
                u64 mOffset = 0;
                std::ifstream mInput = {};
                std::ofstream mOutput = {};
                std::vector<char> mBuffer = std::vector<char>(BYTES_PER_FRAME);

            public:
                copy_task(plan work, async_reply reply, std::shared_ptr<std::string> progress, f64 start)
                  : mWork(std::move(work)), mReply(std::move(reply)), mProgress(std::move(progress)), mStart(start) {}

                ~copy_task() override {
                    cancel();
                }

                void release_engine(editor_context &) override {
                    cancel();
                }

                bool tick(editor_context &context) override {
                    if (!mReply.is_valid()) {
                        cancel();
                        return true;
                    }
                    if (mIndex < mWork.sources.size()) {
                        const auto copied = copy_frame(context);
                        if (copied.has_value()) {
                            return false;
                        }
                        fail(copied.get_error());
                        return true;
                    }
                    if (context.is_dragging()) {
                        return false;
                    }
                    auto result = publish(context, mWork);
                    if (!result.has_value()) {
                        fail(result.get_error());
                        return true;
                    }
                    clean_stage(mWork.location.project, mWork.stage, false);
                    mWork.stage.clear();
                    mReply.succeed_mutation(std::move(result).value());
                    return true;
                }

            private:
                void cancel() {
                    if (mWork.stage.empty()) {
                        return;
                    }
                    mInput.close();
                    mOutput.close();
                    clean_stage(mWork.location.project, mWork.stage, true);
                    mWork.stage.clear();
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "Duplicate was cancelled.");
                    }
                }

                void fail(const core::error &error) {
                    mReply.fail(classify_error(error), error.message());
                    cancel();
                }

                [[nodiscard]] core::result<void> copy_frame(editor_context &context) {
                    CONJURE_TRY(check_available(context));
                    usize left = BYTES_PER_FRAME;
                    const auto stop = std::min(mIndex + ENTRIES_PER_FRAME, mWork.sources.size());
                    while (mIndex < stop && left > 0) {
                        const auto &item = mWork.sources[mIndex];
                        const auto target = mWork.stage / native(item.staged);
                        if (item.folder) {
                            CONJURE_TRY(vfs::create_native_directory(target));
                        } else {
                            CONJURE_TRY_ASSIGN(const bool done, copy_file(item, target, left));
                            if (!done) {
                                break;
                            }
                        }
                        ++mIndex;
                    }
                    if (mIndex == mWork.sources.size()) {
                        const auto count = mWork.saved->files;
                        *mProgress = std::format("Importing {} {}", count, count == 1 ? "file" : "files");
                        return core::status::success();
                    }
                    const auto elapsed = context.imports().clock().now_seconds() - mStart;
                    const auto total = mWork.saved->bytes;
                    *mProgress = std::format(
                      "Copying {} of {}", core::str::format_short_bytes(mCopied), core::str::format_short_bytes(total)
                    );
                    if (elapsed > 0.0 && mCopied && mIndex) {
                        const auto bytes = static_cast<f64>(total - mCopied) / static_cast<f64>(mCopied);
                        const auto files = static_cast<f64>(mWork.sources.size() - mIndex) / static_cast<f64>(mIndex);
                        const auto seconds = std::format("{:.0f}", elapsed * std::max(bytes, files));
                        *mProgress += std::format(
                          " (about {} {} left)", seconds, seconds == "1" ? "second" : "seconds"
                        );
                    }
                    return core::status::success();
                }

                [[nodiscard]] core::result<bool> copy_file(
                  const source &item, const std::filesystem::path &target, usize &left
                ) {
                    const auto original = mWork.location.assets / native(item.path);
                    const bool verbatim = item.replacement.empty();
                    const u64 bytes = verbatim ? item.size : item.replacement.size();
                    if (!mOutput.is_open()) {
                        CONJURE_TRY_ASSIGN(const auto stamp, moving::identity(original, false));
                        const auto present = vfs::native_kind_of(target);
                        if (present.has_value() || present.get_error().generic_code() != core::error_code::NOT_FOUND ||
                            stamp != mWork.original.find(item.path)->second) {
                            return changed(item.path);
                        }
                        if (verbatim) {
                            mInput.open(core::native_path(original), std::ios::binary);
                            if (!mInput) {
                                return changed(item.path);
                            }
                        }
                        mOutput.open(core::native_path(target), std::ios::binary);
                    }
                    const auto count = static_cast<usize>(std::min<u64>(bytes - mOffset, left));
                    const auto amount = static_cast<std::streamsize>(count);
                    if (verbatim) {
                        mInput.read(mBuffer.data(), amount);
                        if (!mInput) {
                            return changed(item.path);
                        }
                        mOutput.write(mBuffer.data(), amount);
                    } else {
                        mOutput.write(item.replacement.data() + mOffset, amount);
                    }
                    mCopied += count;
                    mOffset += count;
                    left -= count;
                    if (mOffset == bytes) {
                        if (verbatim) {
                            mInput.close();
                        }
                        mOutput.close();
                        mOffset = 0;
                    }
                    if (!mOutput) {
                        return support::io_error(std::format("Could not copy {}. Check available space.", item.path));
                    }
                    return mOffset == 0;
                }
        };

    }   // namespace

    core::result<command_outcome> duplicate(command_invocation &invocation, const history *previous) {
        auto &context = invocation.context;
        support::tell_history(invocation, true);
        CONJURE_TRY(check_available(context));
        auto &store = context.undo_payloads();
        if (store.duplicate_progress()) {
            return core::make_error(protocol_error_code::BUSY, "Wait for Duplicate to finish.");
        }
        if (invocation.takingBack) {
            if (!previous) {
                return support::invalid_args("This copy has no Undo record.");
            }
            CONJURE_TRY_ASSIGN(auto result, replay(context, *previous, invocation.files.undo));
            invocation.reply.succeed_mutation(std::move(result));
            return command_outcome{};
        }
        if (context.dispatcher().requires_synchronous_completion() ||
            context.dispatcher().exceeds_pending_limit(invocation.clientId)) {
            return core::make_error(protocol_error_code::BUSY, "Duplicate needs an available asynchronous request.");
        }
        plan work = {};
        CONJURE_TRY(prepare(work, context, invocation.args["assets"]));
        if (!context.undo().fits({work.saved->memory(), work.saved->bytes})) {
            clean_stage(work.location.project, work.stage, true);
            return support::invalid_args("This copy exceeds the Undo limit. Duplicate fewer files at once.");
        }
        auto progress = std::make_shared<std::string>("Copying assets");
        store.track_duplicate(progress);
        invocation.reply.exempt_from_timeout();
        context.add_frame_task(std::make_unique<copy_task>(
          std::move(work), invocation.reply, std::move(progress), context.imports().clock().now_seconds()
        ));
        return command_outcome{};
    }

}   // namespace conjure::editor::duplicating
