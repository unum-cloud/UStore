/**
 *  @file test/nvme/ring.cpp
 *  @author Ash Vardanian
 *  @date September 18, 2026
 *  @brief The ring contract, run against the RAM class and the blocking file class alike, and what
 *      a reader over a ring leaves in flight when that ring fails it.
 *
 *  Every case is written once against @c a_disk and run on both disks, since an NVMe class that
 *  passes only its own suite proves nothing about the contract. The file cases need @c --directory
 *  and want a real filesystem: tmpfs accepts @c O_DIRECT and ignores alignment outright, so a volume
 *  in a scratch directory hides exactly the mistakes the alignment case looks for.
 */
#undef NDEBUG // ! A test's oracle must stay live in every build

#include <cstdio> // `std::fopen`, `std::fwrite`, `std::fclose`

#include <array>   // `std::array`
#include <limits>  // `std::numeric_limits`
#include <span>    // `std::span`
#include <string>  // `std::string`
#include <utility> // `std::move`, `std::pair`

#include "ustore/utilities/types.hpp" // `expected`

#include "ustore/blobs/nvme_compaction.hpp"           // `ring_sections_reader`, `device_section_read_t`
#include "ustore/utilities/nvme_disks.hpp"            // `blocking_files_disk_t`
#include "ustore/utilities/nvme_linux_aio_disk.hpp"   // `linux_aio_files_disk`
#include "ustore/utilities/nvme_linux_spdk_disk.hpp"  // `linux_spdk_disk`
#include "ustore/utilities/nvme_linux_uring_disk.hpp" // `linux_uring_files_disk`
#include "ustore/utilities/nvme_mounts.hpp"           // `any_files_disk`

#include "nvme/ring_cases.hpp" // `ring_cases`, `test_ring_fails_a_misaligned_request`

namespace unum::ustore::test {

using namespace unum::ustore::test::nvme;

static_assert(util::a_disk<util::linux_spdk_disk<atomic_reference, waiter_t>>,
              "The SPDK class is a ring like every other");
static_assert(util::a_disk<util::linux_uring_files_disk<atomic_reference, waiter_t>>,
              "The io_uring class is a ring like every other");
static_assert(util::a_disk<util::linux_aio_files_disk<atomic_reference, waiter_t>>,
              "The Linux AIO class is a ring like every other");
static_assert(util::a_disk<util::any_files_disk<atomic_reference, waiter_t>>,
              "Any file class is a ring like every other");

#pragma region Failing Disks

/** How a failing disk fails the reader that takes it in, and what it still owes that reader. */
struct disk_failures_t {

    /** The submission that fails, counted from one, or zero for none, where every submission before
     *  it takes a single request. */
    std::size_t failing_submission = 0;

    /** Polls left to fail, moving nothing. */
    std::size_t failing_polls = 0;

    /** Requests taken whose completions no poll moved yet. */
    std::size_t in_flight = 0;
};

/** A disk failing as @c disk_failures_t says, as cuFile may once it took requests, which moves one
 *  block per request at most, as cuFile bounds its transfers, and takes device memory for the
 *  host's, so a reader of device sections runs without a device. */
template <typename disk_type_>
    requires util::a_disk<disk_type_>
class failing_disk {
  public:
    using queue_t = typename disk_type_::queue_t;

    failing_disk() noexcept = default;
    failing_disk(disk_type_&& disk, disk_failures_t& failures) noexcept
        : disk_(std::move(disk)), failures_(&failures) {}

    status_t register_media(util::queue_ref_t const& queue_pair) noexcept { return disk_.register_media(queue_pair); }
    expected<util::registered_memory_t> register_memory(std::span<util::byte_t> memory, util::memory_space_t) noexcept {
        return disk_.register_memory(memory, util::memory_space_t::host_k);
    }
    status_t unregister_memory(util::registered_memory_t& memory) noexcept { return disk_.unregister_memory(memory); }
    expected<util::registered_medium_t> register_medium(util::medium_options_t const& request) noexcept {
        return disk_.register_medium(request);
    }
    status_t unregister_medium(util::registered_medium_t& medium) noexcept { return disk_.unregister_medium(medium); }

    expected<std::size_t> submit(util::queue_ref_t const& queue_pair,
                                 std::span<util::request_t const> requests) noexcept {
        if (failures_->failing_submission) {
            if (!--failures_->failing_submission) return status_t {status_code_t::io_k, "The disk takes no more"};
            requests = requests.first(1);
        }
        for (util::request_t const& request : requests)
            if (request.extent.length > block_bytes_k)
                return status_t {status_code_t::invalid_argument_k, "The request is larger than one transfer"};
        auto const [taken, status] = disk_.submit(queue_pair, requests);
        failures_->in_flight = disk_.outstanding(queue_pair);
        if (status.failed()) return status;
        return taken;
    }
    expected<std::size_t> poll_completions(util::queue_ref_t const& queue_pair,
                                           std::span<util::completion_t> into) noexcept {
        if (failures_->failing_polls)
            return --failures_->failing_polls, status_t {status_code_t::io_k, "The disk answers no poll"};
        auto const [moved, status] = disk_.poll_completions(queue_pair, into);
        failures_->in_flight = disk_.outstanding(queue_pair);
        if (status.failed()) return status;
        return moved;
    }
    void cancel(util::queue_ref_t const& queue_pair) noexcept { disk_.cancel(queue_pair); }
    status_t drain(util::queue_ref_t const& queue_pair) noexcept {
        return util::drain_by_polling<waiter_t>(*this, queue_pair);
    }
    std::size_t outstanding(util::queue_ref_t const& queue_pair) const noexcept {
        return disk_.outstanding(queue_pair);
    }
    util::disk_capabilities_t capabilities() const noexcept {
        util::disk_capabilities_t reported = disk_.capabilities();
        reported.max_transfer_bytes = block_bytes_k;
        return reported;
    }

  private:
    disk_type_ disk_;
    disk_failures_t* failures_ = nullptr;
};

/** A read cuts a section into requests its disk takes, and leaves nothing in flight when the disk
 *  fails a poll, or a second submission, after taking requests. When the disk fails that drain too,
 *  the read says its scratch may still be written. Later reads are refused until the disk drains,
 *  then land in their own scratch. */
void test_sections_reader_drains_failed_reads(char const* directory) {
    using disk_t = failing_disk<blocking_files_disk_t>;
    using reader_t = ring_sections_reader<disk_t, waiter_t>;
    std::string const path = fmt::format("{}/{}", directory, "sections.bin");
    test_buffer_t stored = make_buffer(volume_bytes_k);
    paint(whole(stored), 5);
    std::FILE* const file = std::fopen(path.c_str(), "wb");
    if (!expect_true(file != nullptr)) return;
    expect_true(std::fwrite(stored.data(), 1, stored.size(), file) == stored.size());
    expect_true(std::fclose(file) == 0);

    std::size_t const requests = 3, read_bytes = requests * block_bytes_k;
    std::array<device_section_read_t, 1> reads {};
    reads[0].extent = {0, read_bytes};
    resource_constraint_t budget {util::unlimited_resource_k};
    util::medium_options_t medium = volume_request(path.c_str());
    medium.access = util::medium_access_t::read_only_k;
    auto const reader_failing = [&](disk_failures_t& failures) noexcept -> expected<reader_t> {
        util::disk_config_t config;
        config.registered_memory_limit = config.media_limit = 2;
        auto [device, device_status] = util::blocking_files_device_t::make(util::file_buffering_t::buffered_k);
        if (device_status.failed()) return device_status;
        auto [disk, disk_status] = blocking_files_disk_t::make(std::move(device), config, budget);
        if (disk_status.failed()) return disk_status;
        return reader_t::make(disk_t {std::move(disk), failures}, std::span {&medium, 1});
    };
    auto const landed = [&](test_buffer_t& scratch) noexcept {
        return same_bytes(whole(scratch), whole(stored).first(read_bytes));
    };

    for (disk_failures_t failures : {disk_failures_t {.failing_polls = 1}, disk_failures_t {.failing_submission = 2}}) {
        auto [reader, reader_status] = reader_failing(failures);
        if (!expect_status(reader_status, util::status_code_t::success_k)) return;
        test_buffer_t scratch = make_buffer(read_bytes);
        expect_true(reader.read(reads, whole(scratch)) == st::status_t::input_output_k);
        expect_equal(failures.in_flight, 0u);
        expect_true(reader.read(reads, whole(scratch)) == st::status_t::success_k && landed(scratch));
    }

    disk_failures_t failures {.failing_polls = (std::numeric_limits<std::size_t>::max)()};
    test_buffer_t given_up = make_buffer(read_bytes), scratch = make_buffer(read_bytes);
    auto [reader, reader_status] = reader_failing(failures);
    if (!expect_status(reader_status, util::status_code_t::success_k)) return;
    expect_true(reader.read(reads, whole(given_up)) == st::status_t::unknown_k);
    expect_equal(failures.in_flight, requests);
    expect_true(reader.read(reads, whole(scratch)) == st::status_t::input_output_k);
    failures.failing_polls = 0;
    expect_true(reader.read(reads, whole(scratch)) == st::status_t::success_k && landed(scratch));
    expect_equal(failures.in_flight, 0u);
}

#pragma endregion Failing Disks

#pragma region Disk Drivers

/** Mounts the RAM class and runs the suite on it, with and without demanded alignment. */
void memory_disk_cases() {
    resource_constraint_t budget {util::unlimited_resource_k};
    util::disk_config_t config;
    config.registered_memory_limit = 4;
    config.media_limit = 4;

    auto [device, make_device_status] = util::memory_device_t::make();
    auto [disk, make_disk_status] = make_device_status.failed()
                                        ? make_device_status
                                        : memory_disk_t::make(std::move(device), config, budget);
    run_test_case("memory_disk_t::make", [&] { expect_true(make_disk_status.succeeded()); });
    if (make_disk_status.failed()) return;
    on_medium("memory_disk_t::register_medium", disk, volume_request("memory"),
              [&](medium_reference_t medium) { ring_cases("memory_disk_t", disk, medium); });
    run_test_case("test_ring_holds_a_medium_in_flight<memory_disk_t>",
                  test_ring_holds_a_medium_in_flight<memory_disk_t>, disk, volume_request("memory_viewed"));

    auto [strict_device, make_strict_device_status] = util::memory_device_t::make(portable_alignment_k);
    auto [strict_disk, make_strict_disk_status] = make_strict_device_status.failed()
                                                      ? make_strict_device_status
                                                      : memory_disk_t::make(std::move(strict_device), config, budget);
    run_test_case("memory_disk_t::make(portable_alignment_k)",
                  [&] { expect_true(make_strict_disk_status.succeeded()); });
    if (make_strict_disk_status.failed()) return;
    on_medium("memory_disk_t::register_medium(portable_alignment_k)", strict_disk, volume_request("memory_strict"),
              [&](medium_reference_t medium) {
                  run_test_case("test_ring_fails_a_misaligned_request<memory_disk_t>",
                                test_ring_fails_a_misaligned_request<memory_disk_t>, strict_disk, medium);
              });
}

/** Mounts the blocking file class on a preallocated volume and runs the suite on it. */
void blocking_files_disk_cases(char const* directory) {
    resource_constraint_t budget {util::unlimited_resource_k};
    util::disk_config_t config;
    config.registered_memory_limit = 4;
    config.media_limit = 4;

    auto [device, make_device_status] = util::blocking_files_device_t::make(util::file_buffering_t::buffered_k);
    auto [disk, make_disk_status] = make_device_status.failed()
                                        ? make_device_status
                                        : blocking_files_disk_t::make(std::move(device), config, budget);
    run_test_case("blocking_files_disk_t::make(file_buffering_t::buffered_k)",
                  [&] { expect_true(make_disk_status.succeeded()); });
    if (make_disk_status.failed()) return;
    std::string const path = fmt::format("{}/{}", directory, "volume.bin");
    on_medium("blocking_files_disk_t::register_medium(file_buffering_t::buffered_k)", disk,
              volume_request(path.c_str()),
              [&](medium_reference_t medium) { ring_cases("blocking_files_disk_t", disk, medium); });
    std::string const viewed_path = fmt::format("{}/{}", directory, "volume_viewed.bin");
    run_test_case("test_ring_holds_a_medium_in_flight<blocking_files_disk_t>",
                  test_ring_holds_a_medium_in_flight<blocking_files_disk_t>, disk, volume_request(viewed_path.c_str()));
    std::string const durable_path = fmt::format("{}/{}", directory, "volume_durable.bin");
    run_test_case("test_ring_keeps_what_it_flushed<blocking_files_disk_t>",
                  test_ring_keeps_what_it_flushed<blocking_files_disk_t>, disk, volume_request(durable_path.c_str()));
    std::string const deallocated_path = fmt::format("{}/{}", directory, "volume_deallocated.bin");
    run_test_case("test_ring_deallocates_a_file_extent<blocking_files_disk_t>",
                  test_ring_deallocates_a_file_extent<blocking_files_disk_t>, disk,
                  volume_request(deallocated_path.c_str()));

    auto [strict_device,
          make_strict_device_status] = util::blocking_files_device_t::make(util::file_buffering_t::unbuffered_k);
    auto [strict_disk, make_strict_disk_status] = make_strict_device_status.failed()
                                                      ? make_strict_device_status
                                                      : blocking_files_disk_t::make(std::move(strict_device), config,
                                                                                    budget);
    run_test_case("blocking_files_disk_t::make(file_buffering_t::unbuffered_k)",
                  [&] { expect_true(make_strict_disk_status.succeeded()); });
    if (make_strict_disk_status.failed()) return;
    std::string const strict_path = fmt::format("{}/{}", directory, "volume_unbuffered.bin");
    on_medium("blocking_files_disk_t::register_medium(file_buffering_t::unbuffered_k)", strict_disk,
              volume_request(strict_path.c_str()), [&](medium_reference_t medium) {
                  run_test_case("test_ring_fails_a_misaligned_request<blocking_files_disk_t>",
                                test_ring_fails_a_misaligned_request<blocking_files_disk_t>, strict_disk, medium);
              });
    std::string const logical_block_path = fmt::format("{}/{}", directory, "volume_logical_block.bin");
    run_test_case("test_ring_reports_a_logical_block<blocking_files_disk_t>",
                  test_ring_reports_a_logical_block<blocking_files_disk_t>, strict_disk,
                  volume_request(logical_block_path.c_str()));
}

/** Opens every file class this machine has through @c any_files_disk::make, as a file beside a
 *  database would, and keeps what it flushed on each. */
void files_disk_nvme_classes(char const* directory) {
    using files_disk_t = util::any_files_disk<atomic_reference, waiter_t>;
    resource_constraint_t budget {util::unlimited_resource_k};
    util::linux_uring_probe_t const linux_uring = files_disk_t::linux_uring_disk_t::probe();
    util::linux_aio_probe_t const linux_aio = files_disk_t::linux_aio_disk_t::probe();
    std::array<fu_memory_domain_id_t, 1> const anywhere {-1};
    for (auto const [nvme_class, name] : {std::pair {util::nvme_class_t::posix_k, "posix"},
                                          std::pair {util::nvme_class_t::linux_uring_k, "linux_uring"},
                                          std::pair {util::nvme_class_t::linux_aio_k, "linux_aio"}}) {
        std::string const label = fmt::format("test_ring_keeps_what_it_flushed<any_files_disk::make({})>", name);
        // Asking for AIO falls back to blocking files, so only an NVMe class the probe answers runs
        auto [probed, probe_status] = util::probed_nvme_class(nvme_class, linux_uring, linux_aio);
        if (probe_status.failed() || probed != nvme_class) {
            run_test_case(label.c_str(), [] { return case_result_t::skipped("the kernel refuses this NVMe class"); });
            continue;
        }
        auto [disk, make_disk_status] = files_disk_t::make(nvme_class, 4, budget);
        auto [queues, make_queues_status] = util::nvme_queues_t::make(nvme_class, util::blocking_queues_config_k,
                                                                      anywhere);
        if (make_disk_status.failed() || make_queues_status.failed()) {
            run_test_case(label.c_str(), [&] {
                expect_true(make_disk_status.succeeded());
                expect_true(make_queues_status.succeeded());
            });
            continue;
        }
        std::string const path = fmt::format("{}/volume_{}.bin", directory, name);
        run_test_case(label.c_str(), [&] {
            expect_true(disk.nvme_class() == nvme_class);
            auto [channel, channel_status] = queues.reading_channel_with_disk_media(0, disk);
            expect_true(channel_status.succeeded());
            if (channel_status.succeeded())
                test_ring_keeps_what_it_flushed_on(disk, channel->queue_pair(), volume_request(path.c_str()));
        });
    }
    run_test_case("any_files_disk::make(other NVMe classes)", [&] {
        for (util::nvme_class_t const other :
             {util::nvme_class_t::unknown_k, util::nvme_class_t::memory_k, util::nvme_class_t::linux_spdk_k})
            expect_status(files_disk_t::make(other, 1, budget).status(), util::status_code_t::invalid_argument_k);
    });
}

#pragma endregion Disk Drivers

} // namespace unum::ustore::test

int main(int argc, char** argv) {
    using namespace unum::ustore;
    using namespace unum::ustore::test;

    start_test_run(argc, argv);
    run_test_case("test_countdown_keeps_one_failure_whole", test_countdown_keeps_one_failure_whole);
    memory_disk_cases();

    auto [directory, directory_status] = scratch_directory_t::make(test_run.settings.directory);
    if (st::failed(directory_status)) {
        fmt::println(stderr, "  the working directory would not open");
        return 1;
    }
    if (directory.path()) {
        blocking_files_disk_cases(directory.path()), files_disk_nvme_classes(directory.path());
        run_test_case("test_sections_reader_drains_failed_reads", test_sections_reader_drains_failed_reads,
                      directory.path());
    }
    else run_test_case("blocking_files_disk_t::make", [] { return case_result_t::skipped(needs_directory_k); });

    return finish_test_run();
}
