/*
 * Copyright 2024-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2016-2022 GoPro Inc.
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#ifndef VKCONTEXT_H
#define VKCONTEXT_H

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

#include "ctx.h"
#include "libnopeutil/pthread_compat.h"
#include "nopegpu/nopegpu.h"
#include "vulkan/vkfunctions.h"

struct vkcontext {
    uint32_t api_version;
    VkInstance instance;
    VkLayerProperties *layers;
    uint32_t nb_layers;
    VkExtensionProperties *extensions;
    uint32_t nb_extensions;
    VkDebugUtilsMessengerEXT debug_callback;

    VkExtensionProperties *device_extensions;
    uint32_t nb_device_extensions;

#if defined(TARGET_LINUX)
    int own_x11_display;
    void *x11_display;
#endif

    VkPhysicalDevice *phy_devices;
    uint32_t nb_phy_devices;
    VkPhysicalDevice phy_device;
    VkPhysicalDeviceProperties phy_device_props;
    uint32_t graphics_queue_index;
    uint32_t present_queue_index;
    VkQueue graphic_queue;
    VkQueue present_queue;
    VkDevice device;
    VkPipelineCache pipeline_cache;

    /*
     * Serializes access to the shared graphic_queue / present_queue and to
     * device-wide operations (vkDeviceWaitIdle).
     */
    pthread_mutex_t queue_lock;
    bool queue_lock_initialized;

    enum ngpu_format preferred_depth_format;
    enum ngpu_format preferred_depth_stencil_format;

    VkPhysicalDeviceFeatures dev_features;
    VkPhysicalDeviceVulkan11Features dev_features_vk11;
    VkPhysicalDeviceVulkan12Features dev_features_vk12;
    VkPhysicalDeviceMemoryProperties phydev_mem_props;
    VkPhysicalDeviceLimits phydev_limits;

    bool instance_initialized;
    bool device_initialized;

    struct vk_functions funcs;
#if !NGPU_VULKAN_STATIC
    void *libvulkan;
#endif
};

struct vkcontext *ngpu_vkcontext_create(void);
VkResult ngpu_vkcontext_init(struct vkcontext *s, const struct ngpu_ctx_params *params, VkSurfaceKHR *surfacep);

VkResult ngpu_vkcontext_query_swapchain_support(struct vkcontext *s, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR *surface_caps,
                                                VkSurfaceFormatKHR **surface_formats, uint32_t *nb_surface_formats,
                                                VkPresentModeKHR **present_modes, uint32_t *nb_present_modes);

void *ngpu_vkcontext_get_proc_addr(struct vkcontext *s, const char *name);
int ngpu_vkcontext_has_extension(const struct vkcontext *s, const char *name, int device);
int ngpu_vkcontext_has_extensions(const struct vkcontext *s, size_t extension_count, const char * const *extensions, int device);
VkFormat ngpu_vkcontext_find_supported_format(struct vkcontext *s, const VkFormat *formats,
                                              VkImageTiling tiling, VkFormatFeatureFlags features);
uint32_t ngpu_vkcontext_find_memory_type(struct vkcontext *s, uint32_t type, VkMemoryPropertyFlags props);
void ngpu_vkcontext_freep(struct vkcontext **sp);

#endif /* VKCONTEXT_H */
