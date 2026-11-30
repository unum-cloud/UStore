# An empty value is a real choice, so the environment seeds the list whenever it names one at all.
set(ustore_modalities_default_ "strings;docs;graph;pages")
if (DEFINED ENV{USTORE_MODALITIES})
    set(ustore_modalities_default_ "$ENV{USTORE_MODALITIES}")
endif ()
set(USTORE_MODALITIES
    "${ustore_modalities_default_}"
    CACHE STRING "Modalities to compile beside blobs, a list such as strings;docs;graph;pages, or empty for blobs alone"
)

# Declares the modality @p name_ of `ustore_modality_t` value `VALUE` as one a build may leave out, setting
# `ustore_modality_<name>_kept_` and, when `USTORE_MODALITIES` names it, its bit of `ustore_modalities_mask_`.
function (ustore_modality name_)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "VALUE" "")
    set(ustore_modality_choices_
        ${ustore_modality_choices_} ${name_}
        PARENT_SCOPE
    )
    set(kept_ OFF)
    if (name_ IN_LIST USTORE_MODALITIES)
        set(kept_ ON)
        math(EXPR ustore_modalities_mask_ "${ustore_modalities_mask_} | (1 << ${arg_VALUE})")
        set(ustore_modalities_mask_
            ${ustore_modalities_mask_}
            PARENT_SCOPE
        )
    endif ()
    set(ustore_modality_${name_}_kept_
        ${kept_}
        PARENT_SCOPE
    )
endfunction ()

# Blobs is the core every other modality and the system collections stand on, so its bit is always set and it is no
# choice of the list.
math(EXPR ustore_modalities_mask_ "1 << 1")
set(ustore_modality_choices_)
ustore_modality(strings VALUE 4)
ustore_modality(docs VALUE 2)
ustore_modality(graph VALUE 3)
ustore_modality(pages VALUE 5)

set(ustore_modalities_seen_)
foreach (name_ IN LISTS USTORE_MODALITIES)
    if (name_ MATCHES ",")
        message(FATAL_ERROR "USTORE_MODALITIES separates names with ';', not ',': \"${USTORE_MODALITIES}\"")
    endif ()
    if (name_ IN_LIST ustore_modalities_seen_)
        message(FATAL_ERROR "USTORE_MODALITIES repeats \"${name_}\"; choose from ${ustore_modality_choices_}")
    endif ()
    if (NOT name_ IN_LIST ustore_modality_choices_)
        message(FATAL_ERROR "USTORE_MODALITIES names no modality \"${name_}\"; choose from ${ustore_modality_choices_}")
    endif ()
    list(APPEND ustore_modalities_seen_ ${name_})
endforeach ()
message(STATUS "UStore: modalities beside blobs: ${USTORE_MODALITIES}")

configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/ustore_features.h.in" "${PROJECT_BINARY_DIR}/generated/ustore_features.h" @ONLY
)
