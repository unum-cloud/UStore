/**
 *  @file src/ram/engine.cpp
 *  @author Ash Vardanian
 *  @date January 9, 2023
 *  @brief The in-memory engine's C surface: an init final on return and an open the router runs.
 */
#include "opens.hpp" // `init`, `open`, `route_init`, `serve_open`

using namespace unum::ustore::ram;

#pragma region C ABI

void ustore_database_init_ram(ustore_database_init_ram_t* arguments) {
    if (arguments->database) *arguments->database = nullptr;
    finish(*arguments->outcome, serve_open<ustore_database_init_ram_t, &init>(*arguments, {}));
}

void ustore_database_open_ram(ustore_database_open_ram_t* arguments) { route_init<&ram::open>(arguments); }

#pragma endregion C ABI
