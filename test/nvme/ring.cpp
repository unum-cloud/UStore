/**
 *  @file test/nvme/ring.cpp
 *  @author Ash Vardanian
 *  @date September 18, 2026
 *  @brief The ring contract, run against the RAM transport and the blocking file transport alike.
 *
 *  Every case is written once against @c a_disk and run on both disks, since a transport that
 *  passes only its own suite proves nothing about the contract. The file cases need @c --directory
 *  and want a real filesystem: tmpfs accepts @c O_DIRECT and ignores alignment outright, so a volume
 *  in a scratch directory hides exactly the mistakes the alignment case looks for.
 */
#undef NDEBUG // ! A test's oracle must stay live in every build

#include <array>   // `std::array`
#include <string>  // `std::string`
#include <utility> // `std::move`, `std::pair`

#include "ustore/utilities/types.hpp" // `expected`

#include "ustore/utilities/nvme_disks.hpp"            // `blocking_files_disk_t`
#include "ustore/utilities/nvme_linux_aio_disk.hpp"   // `linux_aio_files_disk`
#include "ustore/utilities/nvme_linux_spdk_disk.hpp"  // `linux_spdk_disk`
#include "ustore/utilities/nvme_linux_uring_disk.hpp" // `linux_uring_files_disk`
#include "ustore/utilities/nvme_mounts.hpp"           // `any_files_disk`

#include "nvme/ring_cases.hpp" // `ring_cases`, `test_ring_fails_a_misaligned_request`

namespace unum::ustore::test {

using namespace unum::ustore::test::nvme;

static_assert(util::a_disk<util::linux_spdk_disk<atomic_reference, waiter_t>>,
              "The SPDK transport is a ring like every other");
static_assert(util::a_disk<util::linux_uring_files_disk<atomic_reference, waiter_t>>,
              "The io_uring transport is a ring like every other");
static_assert(util::a_disk<util::linux_aio_files_disk<atomic_reference, waiter_t>>,
              "The Linux AIO transport is a ring like every other");
static_assert(util::a_disk<util::any_files_disk<atomic_reference, waiter_t>>,
              "Any file transport is a ring like every other");

#pragma region Transport Drivers

/** Mounts the RAM transport and runs the suite on it, with and without demanded alignment. */
void memory_transport() {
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

/** Mounts the blocking file transport on a preallocated volume and runs the suite on it. */
void blocking_files_transport(char const* directory) {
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

/** Opens every file transport this machine has through @c any_files_disk::make, as a file beside a
 *  database would, and keeps what it flushed on each. */
void files_disk_transports(char const* directory) {
    using files_disk_t = util::any_files_disk<atomic_reference, waiter_t>;
    resource_constraint_t budget {util::unlimited_resource_k};
    util::linux_uring_probe_t const linux_uring = files_disk_t::linux_uring_disk_t::probe();
    util::linux_aio_probe_t const linux_aio = files_disk_t::linux_aio_disk_t::probe();
    std::array<fu_memory_domain_id_t, 1> const anywhere {-1};
    for (auto const [transport, name] : {std::pair {util::io_transport_t::blocking_k, "blocking"},
                                         std::pair {util::io_transport_t::linux_uring_k, "linux_uring"},
                                         std::pair {util::io_transport_t::linux_aio_k, "linux_aio"}}) {
        std::string const label = fmt::format("test_ring_keeps_what_it_flushed<any_files_disk::make({})>", name);
        // Asking for AIO falls back to blocking files, so only a transport the probe answers runs
        auto [probed, probe_status] = util::probed_transport(transport, linux_uring, linux_aio);
        if (probe_status.failed() || probed != transport) {
            run_test_case(label.c_str(), [] { return case_result_t::skipped("the kernel refuses this transport"); });
            continue;
        }
        auto [disk, make_disk_status] = files_disk_t::make(transport, 4, budget);
        auto [queues, make_queues_status] = util::nvme_queues_t::make(transport, util::blocking_queues_config_k,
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
            expect_true(disk.transport() == transport);
            auto [channel, channel_status] = queues.reading_channel_with_disk_media(0, disk);
            expect_true(channel_status.succeeded());
            if (channel_status.succeeded())
                test_ring_keeps_what_it_flushed_on(disk, channel->queue_pair(), volume_request(path.c_str()));
        });
    }
    run_test_case("any_files_disk::make(other transports)", [&] {
        for (util::io_transport_t const other :
             {util::io_transport_t::automatic_k, util::io_transport_t::memory_k, util::io_transport_t::linux_spdk_k})
            expect_status(files_disk_t::make(other, 1, budget).status(), util::status_code_t::invalid_argument_k);
    });
}

#pragma endregion Transport Drivers

} // namespace unum::ustore::test

int main(int argc, char** argv) {
    using namespace unum::ustore;
    using namespace unum::ustore::test;

    start_test_run(argc, argv);
    run_test_case("test_countdown_keeps_one_failure_whole", test_countdown_keeps_one_failure_whole);
    memory_transport();

    auto [directory, directory_status] = scratch_directory_t::make(test_run.settings.directory);
    if (st::failed(directory_status)) {
        fmt::println(stderr, "  the working directory would not open");
        return 1;
    }
    if (directory.path()) blocking_files_transport(directory.path()), files_disk_transports(directory.path());
    else run_test_case("blocking_files_disk_t::make", [] { return case_result_t::skipped(needs_directory_k); });

    return finish_test_run();
}
