/**
 *  @file src/ram/engine.cpp
 *  @author Ash Vardanian
 *  @date January 9, 2023
 *  @brief Embedded in-memory engine on SmashTable, strictly serializable or snapshot-isolated as configured at open.
 *
 *  Every collection keeps a partitioned multi-version store of its own, of the kind its modality
 *  picks: key UUIDs mapped onto values for blobs, onto JSON text for documents and onto dense
 *  element trees for pages, strings mapped onto 16-byte keys for strings, and the half-edges of a
 *  graph. Documents and pages are edited in place, each edit reading, modifying and writing them
 *  back inside one transaction. No stored key holds its collection. The @c _collections system
 *  collection maps every collection's UUID onto its name and its store, whose kind says its
 *  modality, and the @c _names system collection, a store of the strings kind, maps every name onto
 *  its collection's UUID. Every store is built into one commit order, so a transaction spanning any
 *  number of them publishes under one stamp and a snapshot reads all of them at it. Dropping a
 *  collection retires its store at the drop's stamp, and the store is freed once no reader holds an
 *  older one. A database with a directory persists as one binary image, rewritten whole on a flush,
 *  never on free.
 *
 *  Every CPU class this build compiled has a variant per isolation level, its calls instantiated
 *  in <tt>src/ram/variants_&lt;class&gt;.cpp</tt> with the class's atomic reference and waiter, which the
 *  partition locks own their words through. An open walks the classes newest first and takes the
 *  first one its ceiling fits, ending on the serial floor, and every handle the variant hands out
 *  holds its table.
 */

#include <string_view> // `std::string_view`

#include "ustore/db.h"

#include "lib.hpp" // `route_init`, `cpu_class_t`, `cpu_ladder_t`, `open_fitting_rung`

#include "database.hpp" // `ram_variant`

namespace unum::ustore::ram {

#if USTORE_TARGET_INTEL_ICELAKE
extern template struct ram_variant<cpu_class_t::intel_icelake_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::intel_icelake_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_INTEL_ICELAKE
#if USTORE_TARGET_INTEL_SKYLAKE
extern template struct ram_variant<cpu_class_t::intel_skylake_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::intel_skylake_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_INTEL_SKYLAKE
#if USTORE_TARGET_INTEL_SIERRA
extern template struct ram_variant<cpu_class_t::intel_sierra_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::intel_sierra_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_INTEL_SIERRA
#if USTORE_TARGET_INTEL_HASWELL
extern template struct ram_variant<cpu_class_t::intel_haswell_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::intel_haswell_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_INTEL_HASWELL
#if USTORE_TARGET_AWS_G5
extern template struct ram_variant<cpu_class_t::aws_g5_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::aws_g5_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_AWS_G5
#if USTORE_TARGET_APPLE_M2
extern template struct ram_variant<cpu_class_t::apple_m2_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::apple_m2_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_APPLE_M2
#if USTORE_TARGET_AWS_G2
extern template struct ram_variant<cpu_class_t::aws_g2_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::aws_g2_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_AWS_G2
#if USTORE_TARGET_ALIBABA_C930
extern template struct ram_variant<cpu_class_t::alibaba_c930_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::alibaba_c930_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_ALIBABA_C930
#if USTORE_TARGET_IBM_POWER10
extern template struct ram_variant<cpu_class_t::ibm_power10_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::ibm_power10_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_IBM_POWER10
#if USTORE_TARGET_SERIAL
extern template struct ram_variant<cpu_class_t::serial_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::serial_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_SERIAL
#if USTORE_TARGET_MONOVERSIONED
extern template struct ram_variant<cpu_class_t::monoversioned_k, isolation_t::snapshot_k>;
extern template struct ram_variant<cpu_class_t::monoversioned_k, isolation_t::strict_serializable_k>;
#endif // USTORE_TARGET_MONOVERSIONED

/** Opens a database of @p cpu_class_ at @p isolation into @p database, of @p memory_limit bytes,
 *  its own commits absorbing @p commit_conflicts_limit conflicts. */
template <cpu_class_t cpu_class_>
status_t open_as(ustore_database_t* database, ustore_isolation_t isolation, std::string_view directory,
                 std::size_t memory_limit, std::size_t commit_conflicts_limit) noexcept {
    if (isolation == ustore_isolation_snapshot_k)
        return ram_variant<cpu_class_, isolation_t::snapshot_k>::open(database, directory, memory_limit,
                                                                      commit_conflicts_limit);
    return ram_variant<cpu_class_, isolation_t::strict_serializable_k>::open(database, directory, memory_limit,
                                                                             commit_conflicts_limit);
}

/** Opens the database @p arguments describe into their output, which stays null unless the open succeeds, with the
 *  newest class @p ceiling fits, each lineage newest first, persisting in @p directory unless it is empty. */
template <typename arguments_type_>
status_t open_in(arguments_type_ const& arguments, cpu_ceiling_t ceiling, std::string_view directory) noexcept {
    if (!arguments.database) return {status_code_t::invalid_argument_k, "Need an output for the database"};
    if (arguments.isolation != ustore_isolation_strict_serializable_k &&
        arguments.isolation != ustore_isolation_snapshot_k)
        return {status_code_t::invalid_argument_k, "Unknown isolation"};
    // Every logical core may commit, and a machine whose topology answers nothing counts one; a
    // named limit harvests no topology
    std::size_t conflicts = static_cast<std::size_t>(arguments.commit_conflicts_limit);
    if (!conflicts) {
        auto [topology, topology_status] = util::harvest_topology();
        conflicts = commit_conflicts_budget(topology.logical_cores_count());
    }
    std::size_t const memory_limit = util::saturating_narrow<std::size_t>(arguments.memory_limit);
    return open_fitting_rung(cpu_ladder_t {}, ceiling, [&]<cpu_class_t cpu_class_>() noexcept {
        return open_as<cpu_class_>(arguments.database, arguments.isolation, directory, memory_limit, conflicts);
    });
}

status_t init(ustore_database_init_ram_t const& arguments, cpu_ceiling_t ceiling, view_t const&) noexcept {
    return open_in(arguments, ceiling, {});
}

status_t open(ustore_database_open_ram_t const& arguments, cpu_ceiling_t ceiling, view_t const&) noexcept {
    if (!util::names_path(arguments.directory))
        return {status_code_t::invalid_argument_k, "A database needs a directory"};
    return open_in(arguments, ceiling, chars_of(arguments.directory));
}

} // namespace unum::ustore::ram

using namespace unum::ustore::ram;

#pragma region C ABI

void ustore_database_init_ram(ustore_database_init_ram_t* arguments) { route_init<&init>(arguments); }

void ustore_database_open_ram(ustore_database_open_ram_t* arguments) { route_init<&ram::open>(arguments); }

#pragma endregion C ABI
