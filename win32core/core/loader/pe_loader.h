#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct pe_context {
    uint8_t* image_base;       /* Original file image */
    uint8_t* mapped_base;      /* Loaded PE32+ image */
    size_t image_size;

    uint32_t pe_signature;
    uint16_t machine;
    size_t num_sections;
    uint32_t entry_point_rva;
    uint64_t image_base_full;
    uint32_t section_alignment;
    uint32_t file_alignment;
    uint32_t size_of_image;
    uint32_t size_of_headers;
    uint16_t subsystem;
    uint16_t dll_characteristics;
    uint16_t file_characteristics;
    uint64_t size_of_stack_reserve;
    uint64_t size_of_stack_commit;
    uint32_t num_rva_and_sizes;

    struct { uint32_t rva; uint32_t size; } data_dirs[16];

    struct pe_section {
        char name[8];
        uint32_t virtual_size;
        uint32_t virtual_address;
        uint32_t size_of_raw_data;
        uint32_t pointer_to_raw_data;
        uint32_t characteristics;
        uint8_t* data;
    }* sections;

    struct pe_import {
        char* dll_name;
        struct pe_import_func {
            uint32_t hint;
            char* name;
            uint64_t iat_rva;
            void* resolved_addr;
        }* functions;
        size_t num_functions;
    }* imports;
    size_t num_imports;

    void* entry_point;
    int is_dll;
} pe_context_t;

int pe_load(const uint8_t* data, size_t size, pe_context_t* ctx);
int pe_apply_relocations(pe_context_t* ctx, uint8_t* new_base);
int pe_resolve_imports(pe_context_t* ctx, void* (*resolve_func)(const char* dll, const char* func));
int pe_run_tls_callbacks(pe_context_t* ctx, void* dll_handle, uint32_t reason);
typedef int (*pe_entry_fn)(void*, uint32_t, void*);
int pe_call_entry(pe_context_t* ctx, pe_entry_fn entry, void* instance, uint32_t reason, void* reserved);
void pe_free(pe_context_t* ctx);
