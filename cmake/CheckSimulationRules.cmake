# Both fingerprint targets run this on every build, including incremental re-pins.
# One row per rules number (code/net/sim_rules.h), appended by whoever re-pins: a lane that declares Repin-Sim, or the merge that
# re-pins for it. Two released versions with the same number may play together, so a changed pin without a new number would let
# two games into a match that drifts apart. A change outside the fixtures can repeat a digest: it is still a new number.
cmake_minimum_required(VERSION 3.19)
set(baselines
    "ff711c9ed8db83166e7b8185e6eea12c4e4cec393423f24e885a3b62aba9c712" # 1: the pins of origin/main e8b6b9d593
    "ff711c9ed8db83166e7b8185e6eea12c4e4cec393423f24e885a3b62aba9c712" # 2: same pins; out-of-range whole numbers and NaN fold changed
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
