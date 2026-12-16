/**
 *  @file src/ram/engine.cpp
 *  @author Ash Vardanian
 *  @date January 9, 2023
 *  @brief The in-memory engine's C surface: its two opens as one forward apiece.
 */
#include "opens.hpp" // `init`, `open`, `route_init`

using namespace unum::ustore::ram;

#pragma region C ABI

void ustore_database_init_ram(ustore_database_init_ram_t* arguments) { route_init<&init>(arguments); }

void ustore_database_open_ram(ustore_database_open_ram_t* arguments) { route_init<&ram::open>(arguments); }

#pragma endregion C ABI
