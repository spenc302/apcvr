#include "pe_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define PE_DOS_HEADER_SIZE       64u
#define PE_NT_HEADERS_PREFIX    24u
#define PE_SECTION_HEADER_SIZE  40u
#define PE_IMPORT_DESC_SIZE     20u
#define PE_IMPORT_BY_ORDINAL64  (UINT64_C(1) << 63)
#define PE_DIR_IMPORT            1u
#define PE_DIR_BASERELOC         5u
#define PE_FILE_DLL              0x2000u
#define PE_REL_BASED_ABSOLUTE    0u
#define PE_REL_BASED_DIR64      10u

static int range_ok(size_t total, uint64_t offset, uint64_t length) {
    return offset <= total && length <= (uint64_t)total - offset;
}

static uint16_t read_u16(const uint8_t* p) {
    uint16_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static uint32_t read_u32(const uint8_t* p) {
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static uint64_t read_u64(const uint8_t* p) {
    uint64_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static int mapped_rva_ok(const pe_context_t* ctx, uint64_t rva, uint64_t length) {
    return ctx && ctx->mapped_base && range_ok(ctx->size_of_image, rva, length);
}

static const char* mapped_string(const pe_context_t* ctx, uint64_t rva) {
    if (!mapped_rva_ok(ctx, rva, 1))
        return NULL;

    const char* value = (const char*)(ctx->mapped_base + rva);
    size_t remaining = ctx->size_of_image - (size_t)rva;
    return memchr(value, '\0', remaining) ? value : NULL;
}

int pe_load(const uint8_t* data, size_t size, pe_context_t* ctx) {
    if (!data || !ctx)
        return -1;

    memset(ctx, 0, sizeof(*ctx));

    if (!range_ok(size, 0, PE_DOS_HEADER_SIZE) ||
        data[0] != 'M' || data[1] != 'Z')
        return -1;

    const uint32_t pe_offset = read_u32(data + 0x3c);
    if (!range_ok(size, pe_offset, PE_NT_HEADERS_PREFIX) ||
        read_u32(data + pe_offset) != 0x00004550u)
        return -1;

    ctx->pe_signature = read_u32(data + pe_offset);
    ctx->machine = read_u16(data + pe_offset + 4);
    ctx->num_sections = read_u16(data + pe_offset + 6);
    ctx->file_characteristics = read_u16(data + pe_offset + 22);

    const uint16_t optional_size = read_u16(data + pe_offset + 20);
    const uint64_t optional_offset = (uint64_t)pe_offset + PE_NT_HEADERS_PREFIX;

    /* This loader currently supports PE32+ only (64-bit Windows images). */
    if (optional_size < 112 ||
        !range_ok(size, optional_offset, optional_size) ||
        read_u16(data + optional_offset) != 0x20b)
        return -1;

    const uint8_t* optional = data + optional_offset;
    ctx->entry_point_rva = read_u32(optional + 16);
    ctx->image_base_full = read_u64(optional + 24);
    ctx->section_alignment = read_u32(optional + 32);
    ctx->file_alignment = read_u32(optional + 36);
    ctx->size_of_image = read_u32(optional + 56);
    ctx->size_of_headers = read_u32(optional + 60);
    ctx->subsystem = read_u16(optional + 68);
    ctx->dll_characteristics = read_u16(optional + 70);
    ctx->size_of_stack_reserve = read_u64(optional + 72);
    ctx->size_of_stack_commit = read_u64(optional + 80);
    ctx->num_rva_and_sizes = read_u32(optional + 108);

    if (!ctx->size_of_image || !ctx->size_of_headers ||
        ctx->size_of_headers > size ||
        ctx->size_of_headers > ctx->size_of_image)
        return -1;

    const uint32_t directory_count =
        ctx->num_rva_and_sizes < 16 ? ctx->num_rva_and_sizes : 16;
    const uint32_t available_directories = (optional_size - 112) / 8;
    const uint32_t parsed_directories =
        directory_count < available_directories ? directory_count : available_directories;

    for (uint32_t i = 0; i < parsed_directories; i++) {
        const uint8_t* directory = optional + 112 + i * 8;
        ctx->data_dirs[i].rva = read_u32(directory);
        ctx->data_dirs[i].size = read_u32(directory + 4);
    }

    const uint64_t section_offset = optional_offset + optional_size;
    const uint64_t section_bytes = (uint64_t)ctx->num_sections * PE_SECTION_HEADER_SIZE;

    if (!range_ok(size, section_offset, section_bytes) ||
        section_offset + section_bytes > ctx->size_of_headers)
        return -1;

    ctx->sections = calloc(ctx->num_sections, sizeof(*ctx->sections));
    if (ctx->num_sections && !ctx->sections)
        return -1;

    for (size_t i = 0; i < ctx->num_sections; i++) {
        const uint8_t* source = data + section_offset + i * PE_SECTION_HEADER_SIZE;
        struct pe_section* section = &ctx->sections[i];

        memcpy(section->name, source, sizeof(section->name));
        section->virtual_size = read_u32(source + 8);
        section->virtual_address = read_u32(source + 12);
        section->size_of_raw_data = read_u32(source + 16);
        section->pointer_to_raw_data = read_u32(source + 20);
        section->characteristics = read_u32(source + 36);

        if (!range_ok(size, section->pointer_to_raw_data, section->size_of_raw_data) ||
            !range_ok(ctx->size_of_image, section->virtual_address,
                section->virtual_size > section->size_of_raw_data
                    ? section->virtual_size : section->size_of_raw_data)) {
            pe_free(ctx);
            return -1;
        }

        section->data = (uint8_t*)data + section->pointer_to_raw_data;
    }

    ctx->image_base = (uint8_t*)data;
    ctx->image_size = size;
    ctx->is_dll = (ctx->file_characteristics & PE_FILE_DLL) != 0;
    ctx->entry_point = (void*)(uintptr_t)(ctx->image_base_full + ctx->entry_point_rva);
    return 0;
}

int pe_apply_relocations(pe_context_t* ctx, uint8_t* new_base) {
    if (!ctx || !new_base)
        return -1;

    const uint32_t rva = ctx->data_dirs[PE_DIR_BASERELOC].rva;
    const uint32_t size = ctx->data_dirs[PE_DIR_BASERELOC].size;

    if (!rva || !size)
        return (uintptr_t)new_base == ctx->image_base_full ? 0 : -1;

    if (!range_ok(ctx->size_of_image, rva, size))
        return -1;

    uint64_t cursor = rva;
    const uint64_t end = (uint64_t)rva + size;
    const uint64_t delta = (uint64_t)(uintptr_t)new_base - ctx->image_base_full;

    while (cursor < end) {
        if (end - cursor < 8)
            return -1;

        const uint8_t* block = new_base + cursor;
        const uint32_t page_rva = read_u32(block);
        const uint32_t block_size = read_u32(block + 4);

        if (block_size < 8 || block_size > end - cursor || ((block_size - 8) & 1))
            return -1;

        const size_t entry_count = (block_size - 8) / 2;
        for (size_t i = 0; i < entry_count; i++) {
            const uint16_t entry = read_u16(block + 8 + i * 2);
            const uint16_t type = entry >> 12;
            const uint16_t offset = entry & 0x0fff;

            if (type == PE_REL_BASED_ABSOLUTE)
                continue;

            if (type == PE_REL_BASED_DIR64) {
                const uint64_t target_rva = (uint64_t)page_rva + offset;
                if (!mapped_rva_ok(ctx, target_rva, sizeof(uint64_t)))
                    return -1;

                uint64_t value = read_u64(new_base + target_rva);
                value += delta;
                memcpy(new_base + target_rva, &value, sizeof(value));
            }
        }

        cursor += block_size;
    }

    return 0;
}

int pe_resolve_imports(
        pe_context_t* ctx,
        void* (*resolve_func)(const char* dll, const char* func)) {
    if (!ctx || !ctx->mapped_base || !resolve_func)
        return -1;

    const uint32_t import_rva = ctx->data_dirs[PE_DIR_IMPORT].rva;
    const uint32_t import_size = ctx->data_dirs[PE_DIR_IMPORT].size;

    if (!import_rva && !import_size)
        return 0;

    if (!import_rva || import_size < PE_IMPORT_DESC_SIZE ||
        !mapped_rva_ok(ctx, import_rva, import_size))
        return -1;

    uint64_t descriptor_rva = import_rva;
    const uint64_t import_end = (uint64_t)import_rva + import_size;
    int terminated = 0;

    while (descriptor_rva + PE_IMPORT_DESC_SIZE <= import_end) {
        const uint8_t* descriptor = ctx->mapped_base + descriptor_rva;
        const uint32_t original_first_thunk = read_u32(descriptor);
        const uint32_t name_rva = read_u32(descriptor + 12);
        const uint32_t first_thunk = read_u32(descriptor + 16);

        if (!original_first_thunk && !name_rva && !first_thunk) {
            terminated = 1;
            break;
        }

        const char* dll_name = mapped_string(ctx, name_rva);
        if (!dll_name || !first_thunk)
            return -1;

        const uint64_t lookup_rva = original_first_thunk
            ? original_first_thunk : first_thunk;

        for (uint64_t index = 0; ; index++) {
            const uint64_t thunk_offset = index * sizeof(uint64_t);
            if (!mapped_rva_ok(ctx, lookup_rva + thunk_offset, sizeof(uint64_t)) ||
                !mapped_rva_ok(ctx, (uint64_t)first_thunk + thunk_offset, sizeof(uint64_t)))
                return -1;

            const uint64_t thunk_value =
                read_u64(ctx->mapped_base + lookup_rva + thunk_offset);

            if (!thunk_value)
                break;

            const char* function_name = NULL;
            if (thunk_value & PE_IMPORT_BY_ORDINAL64) {
                function_name = (const char*)(uintptr_t)(thunk_value & 0xffff);
            } else {
                const uint64_t import_name_rva = thunk_value;
                if (!mapped_rva_ok(ctx, import_name_rva, 3))
                    return -1;

                function_name = mapped_string(ctx, import_name_rva + 2);
                if (!function_name)
                    return -1;
            }

            void* address = resolve_func(dll_name, function_name);
            if (!address) {
                fprintf(stderr, "PE: unresolved import %s!%s\n",
                    dll_name,
                    (uintptr_t)function_name <= 0xffff
                        ? "(ordinal import)" : function_name);
                return -1;
            }

            const uint64_t iat_rva = (uint64_t)first_thunk + thunk_offset;
            const uint64_t resolved = (uint64_t)(uintptr_t)address;
            memcpy(ctx->mapped_base + iat_rva, &resolved, sizeof(resolved));
        }

        descriptor_rva += PE_IMPORT_DESC_SIZE;
    }

    return terminated ? 0 : -1;
}

int pe_run_tls_callbacks(pe_context_t* ctx, void* dll_handle, uint32_t reason) {
    (void)ctx;
    (void)dll_handle;
    (void)reason;
    return 0;
}

int pe_call_entry(pe_context_t* ctx, pe_entry_fn entry, void* instance, uint32_t reason, void* reserved) {
    (void)ctx;
    return entry ? entry(instance, reason, reserved) : -1;
}

void pe_free(pe_context_t* ctx) {
    if (!ctx)
        return;

    free(ctx->sections);
    if (ctx->imports) {
        for (size_t i = 0; i < ctx->num_imports; i++) {
            free(ctx->imports[i].dll_name);
            free(ctx->imports[i].functions);
        }
        free(ctx->imports);
    }

    ctx->sections = NULL;
    ctx->imports = NULL;
    ctx->num_imports = 0;
    ctx->num_sections = 0;
}
