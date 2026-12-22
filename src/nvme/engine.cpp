/**
 *  @file src/nvme/engine.cpp
 *  @author Ash Vardanian
 *  @date July 10, 2023
 *  @brief The NVMe engine's C surface: its open and its view as one forward apiece.
 */
#include "opens.hpp" // `open`, `view`, `route_init`

using namespace unum::ustore::nvme;

#pragma region C ABI

void ustore_database_open_nvme(ustore_database_open_nvme_t* arguments) { route_init<&nvme::open>(arguments); }
void ustore_database_view_nvme(ustore_database_view_nvme_t* arguments) { route_init<&nvme::view>(arguments); }

#pragma endregion C ABI
