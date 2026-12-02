#pragma once
#include <cstddef>
#include <cstdint>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#elif !defined(_WIN32)
#include <link.h>
#endif

// Keep the historical Windows guard; ELF PIE code has no fixed address floor.
// Null slots use the dispatcher's separate undefined-routine diagnostic.
inline bool ablCallbackIsBogus(void (*callback)())
{
    const auto address = reinterpret_cast<std::uintptr_t>(callback);
    if (!address) return false;
#ifdef _WIN32
    return address < std::uintptr_t{0x00007F0000000000ULL};
#elif defined(__APPLE__)
    mach_vm_address_t start = address;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const auto status = mach_vm_region(mach_task_self(), &start, &size, VM_REGION_BASIC_INFO_64,
        reinterpret_cast<vm_region_info_t>(&info), &count, &object);
    if (object != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), object);
    return status != KERN_SUCCESS || start > address || address - start >= size || !(info.protection & VM_PROT_EXECUTE);
#else
    struct Query { std::uintptr_t address; bool executable = false; } query{address};
    dl_iterate_phdr([](dl_phdr_info* image, std::size_t, void* context) {
        auto& query = *static_cast<Query*>(context);
        for (unsigned i = 0; i < image->dlpi_phnum; ++i) {
            const auto& segment = image->dlpi_phdr[i];
            if (segment.p_type != PT_LOAD || !(segment.p_flags & PF_X)) continue;
            const auto begin = image->dlpi_addr + segment.p_vaddr;
            if (query.address >= begin && query.address - begin < segment.p_memsz) {
                query.executable = true;
                return 1;
            }
        }
        return 0;
    }, &query);
    return !query.executable;
#endif
}
