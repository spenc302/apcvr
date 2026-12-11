#pragma once

/* DXVK 3.2 Vulkan interop ABI declarations, adapted from
 * src/dxgi/dxgi_interfaces.h at d50d07972917e91e8dbcf1cd526c4c7fe06fbc3c.
 * Copyright (c) 2017 Philip Rebohle; Copyright (c) 2019 Joshua Ashton;
 * Copyright (c) 2019 Robin Kertels; Copyright (c) 2023 Jeffrey Ellison.
 * Distributed under the zlib/libpng license; see licenses/dxvk-LICENSE.
 */

#include <unknwn.h>
#include <d3d11.h>
#include <dxgi.h>
#include <vulkan/vulkan.h>

/*
 * Minimal ABI declarations copied from the pinned DXVK 3.2 interop contract.
 * Keep method order and UUIDs synchronized with src/dxgi/dxgi_interfaces.h.
 */
struct IDXGIVkInteropDevice;
struct D3D11_TEXTURE2D_DESC1;

struct IDXGIVkInteropSurface : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetDevice(
        IDXGIVkInteropDevice** device) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVulkanImageInfo(
        VkImage* image, VkImageLayout* layout, VkImageCreateInfo* info) = 0;
};

struct IDXGIVkInteropDevice : IUnknown {
    virtual void STDMETHODCALLTYPE GetVulkanHandles(
        VkInstance* instance, VkPhysicalDevice* physicalDevice,
        VkDevice* device) = 0;
    virtual void STDMETHODCALLTYPE GetSubmissionQueue(
        VkQueue* queue, uint32_t* queueFamilyIndex) = 0;
    virtual void STDMETHODCALLTYPE TransitionSurfaceLayout(
        IDXGIVkInteropSurface* surface,
        const VkImageSubresourceRange* subresources,
        VkImageLayout oldLayout, VkImageLayout newLayout) = 0;
    virtual void STDMETHODCALLTYPE FlushRenderingCommands() = 0;
    virtual void STDMETHODCALLTYPE LockSubmissionQueue() = 0;
    virtual void STDMETHODCALLTYPE ReleaseSubmissionQueue() = 0;
};

struct IDXGIVkInteropDevice1 : IDXGIVkInteropDevice {
    virtual void STDMETHODCALLTYPE GetSubmissionQueue1(
        VkQueue* queue, uint32_t* queueIndex,
        uint32_t* queueFamilyIndex) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTexture2DFromVkImage(
        const D3D11_TEXTURE2D_DESC1* desc, VkImage image,
        ID3D11Texture2D** texture) = 0;
};

static const GUID IID_IDXGIVkInteropSurface = {
    0x5546cf8c, 0x77e7, 0x4341, {0xb0,0x5d,0x8d,0x4d,0x50,0x00,0xe7,0x7d}
};
static const GUID IID_IDXGIVkInteropDevice = {
    0xe2ef5fa5, 0xdc21, 0x4af7, {0x90,0xc4,0xf6,0x7e,0xf6,0xa0,0x93,0x23}
};
static const GUID IID_IDXGIVkInteropDevice1 = {
    0xe2ef5fa5, 0xdc21, 0x4af7, {0x90,0xc4,0xf6,0x7e,0xf6,0xa0,0x93,0x24}
};
