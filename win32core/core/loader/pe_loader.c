#include "pe_loader.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

// Minimal PE32+ loader - implements just enough to load a simple .exe
// Full implementation: parse DOS header → NT headers → sections → imports → relocations → TLS

int pe_load(const uint8_t* data, size_t size, pe_context_t* ctx) {
    memset(ctx, 0, sizeof(pe_context_t));
    
    // DOS header
    if (size < 64) return -1;
    if (data[0] != 'M' || data[1] != 'Z') return -1;
    uint32_t pe_offset = *(uint32_t*)(data + 0x3C);
    if (pe_offset + 24 > size) return -1;
    
    // NT headers
    if (data[pe_offset] != 'P' || data[pe_offset+1] != 'E') return -1;
    ctx->pe_signature = *(uint32_t*)(data + pe_offset);
    ctx->machine = *(uint16_t*)(data + pe_offset + 4);
    ctx->num_sections = *(uint16_t*)(data + pe_offset + 6);
    ctx->entry_point_rva = *(uint32_t*)(data + pe_offset + 0x28);
    ctx->image_base_full = *(uint64_t*)(data + pe_offset + 0x30);
    ctx->section_alignment = *(uint32_t*)(data + pe_offset + 0x38);
    ctx->file_alignment = *(uint32_t*)(data + pe_offset + 0x3C);
    ctx->size_of_image = *(uint32_t*)(data + pe_offset + 0x50);
    ctx->size_of_headers = *(uint32_t*)(data + pe_offset + 0x54);
    ctx->subsystem = *(uint16_t*)(data + pe_offset + 0x5C);
    ctx->dll_characteristics = *(uint16_t*)(data + pe_offset + 0x5E);
    ctx->size_of_stack_reserve = *(uint64_t*)(data + pe_offset + 0x60);
    ctx->size_of_stack_commit = *(uint64_t*)(data + pe_offset + 0x68);
    ctx->num_rva_and_sizes = *(uint32_t*)(data + pe_offset + 0x74);
    
    // Data directories
    for (int i = 0; i < 16 && i < ctx->num_rva_and_sizes; i++) {
        ctx->data_dirs[i].rva = *(uint32_t*)(data + pe_offset + 0x78 + i*8);
        ctx->data_dirs[i].size = *(uint32_t*)(data + pe_offset + 0x7C + i*8);
    }
    
    // Sections
    ctx->sections = calloc(ctx->num_sections, sizeof(*ctx->sections));
    uint32_t sec_offset = pe_offset + 0xF8;
    for (size_t i = 0; i < ctx->num_sections; i++) {
        memcpy(ctx->sections[i].name, data + sec_offset + i*40, 8);
        ctx->sections[i].virtual_size = *(uint32_t*)(data + sec_offset + i*40 + 8);
        ctx->sections[i].virtual_address = *(uint32_t*)(data + sec_offset + i*40 + 12);
        ctx->sections[i].size_of_raw_data = *(uint32_t*)(data + sec_offset + i*40 + 16);
        ctx->sections[i].pointer_to_raw_data = *(uint32_t*)(data + sec_offset + i*40 + 20);
        ctx->sections[i].characteristics = *(uint32_t*)(data + sec_offset + i*40 + 36);
        ctx->sections[i].data = (uint8_t*)data + ctx->sections[i].pointer_to_raw_data;
    }
    
    ctx->is_dll = (ctx->dll_characteristics & 0x2000) != 0; // IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE
    ctx->entry_point = (void*)(ctx->image_base_full + ctx->entry_point_rva);
    
    return 0;
}

int pe_apply_relocations(pe_context_t* ctx, uint8_t* new_base) {
    // Find relocation directory (index 5)
    if (ctx->data_dirs[5].size == 0) return 0;
    uint8_t* reloc_base = new_base + ctx->data_dirs[5].rva;
    uint8_t* reloc_end = reloc_base + ctx->data_dirs[5].size;
    
    while (reloc_base < reloc_end) {
        uint32_t page_rva = *(uint32_t*)reloc_base;
        uint32_t block_size = *(uint32_t*)(reloc_base + 4);
        uint16_t* entries = (uint16_t*)(reloc_base + 8);
        size_t num_entries = (block_size - 8) / 2;
        
        for (size_t i = 0; i < num_entries; i++) {
            uint16_t entry = entries[i];
            uint16_t type = entry >> 12;
            uint16_t offset = entry & 0xFFF;
            if (type == 10) { // IMAGE_REL_BASED_DIR64
                uint64_t* addr = (uint64_t*)(new_base + page_rva + offset);
                *addr += (uint64_t)new_base - ctx->image_base_full;
            }
        }
        reloc_base += block_size;
    }
    return 0;
}

int pe_resolve_imports(pe_context_t* ctx, void* (*resolve_func)(const char* dll, const char* func)) {
    // Import directory is index 1
    if (ctx->data_dirs[1].size == 0) return 0;
    // TODO: Parse import descriptors, call resolve_func for each
    return 0;
}

int pe_run_tls_callbacks(pe_context_t* ctx, void* dll_handle, uint32_t reason) {
    // TLS directory is index 9
    return 0;
}

int pe_call_entry(pe_context_t* ctx, pe_entry_fn entry, void* instance, uint32_t reason, void* reserved) {
    return entry(instance, reason, reserved);
}

void pe_free(pe_context_t* ctx) {
    free(ctx->sections);
    if (ctx->imports) {
        for (size_t i = 0; i < ctx->num_imports; i++) {
            free(ctx->imports[i].dll_name);
            free(ctx->imports[i].functions);
        }
        free(ctx->imports);
    }
}