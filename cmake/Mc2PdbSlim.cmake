# Shipped-PDB slimming (MSVC RelWithDebInfo). Two cuts on one link:
#  1. PRE_LINK deletes the old PDB. link.exe reuses an existing PDB and keeps every stale type record across relinks
#     (a 156 MB fresh link grew to 300 MB in the build tree, TPI 44 MB -> 150 MB), so each link starts from nothing.
#  2. /PDBSTRIPPED writes <stem>.stripped.pdb beside the exe: same GUID and age as the full PDB, public symbols only
#     (function names in a crash stack, no types, locals or line numbers; about 20 MB instead of 156 MB). Installs and
#     releases ship the stripped file renamed to <name>.pdb; the full PDB is archived per build in the symbol store
#     (tools/symstore.py, G:/mc2-crashes/symbols), so a dump from any shipped build still symbolizes with lines.
# <stem> has no spaces (a link option cannot carry one): scripts/deploy_payload.stripped_pdb_name derives the same name.
function(mc2_slim_pdb target stem)
    if(NOT MSVC)
        return()
    endif()
    add_custom_command(TARGET ${target} PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E remove -f "$<TARGET_PDB_FILE:${target}>"
        VERBATIM)
    # LINK_FLAGS_<CONFIG>, not target_link_options: other executables copy mc2's LINK_OPTIONS and would overwrite this file with their
    # own pdb. The exe lands in the calling directory's binary dir (no RUNTIME_OUTPUT_DIRECTORY on these targets).
    set_property(TARGET ${target} APPEND_STRING PROPERTY LINK_FLAGS_RELWITHDEBINFO
        " /PDBSTRIPPED:${CMAKE_CURRENT_BINARY_DIR}/${stem}.stripped.pdb")
endfunction()
