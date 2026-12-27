# Both fingerprint targets run this on every build, including incremental re-pins.
# Append one row per rules number. A change outside the fixtures can repeat a digest.
cmake_minimum_required(VERSION 3.19)
set(baselines
    "08e9bffc4c745bb219458091ca193d35b23019d3c3127b62ea074ecfc5966106" # 1
)
list(LENGTH baselines latest)
list(GET baselines -1 expected)

set(root "${CMAKE_CURRENT_LIST_DIR}/..")
file(READ "${root}/code/net/sim_rules.h" declaration)
if(NOT declaration MATCHES "simulationRules = ([1-9][0-9]*);")
    message(FATAL_ERROR "Missing multiplayer simulation rules number")
endif()
set(number "${CMAKE_MATCH_1}")

# Ignore recording metadata (commit, comments, whitespace) and the data overlay.
# Include the fixture names so dropping a mission cannot silently weaken the check.
set(dir "${root}/tests/smoke/sim_determinism")
file(GLOB rows RELATIVE "${dir}" "${dir}/*.json")
list(REMOVE_ITEM rows data_overlay.json)
set(results "")
foreach(row IN LISTS rows)
    file(READ "${dir}/${row}" json)
    string(APPEND results "${row}")
    # The schema-2 acceptance chain excludes cosmetic RNG. Full and visible are diagnostics.
    foreach(field mission frames seed chain_schema chain)
        string(JSON value GET "${json}" "${field}")
        string(APPEND results "|${value}")
    endforeach()
    string(APPEND results "\n")
endforeach()
string(SHA256 actual "${results}")
if(NOT rows OR NOT number EQUAL latest OR NOT actual STREQUAL expected)
    message(FATAL_ERROR "Determinism results do not match simulation rules ${number}. "
        "Investigate the change. For intentional simulation changes raise simulationRules "
        "and append a new rules row for ${actual}.")
endif()
