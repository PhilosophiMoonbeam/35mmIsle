#!/usr/bin/env python3
"""Acquire digest-checked immutable RDP inputs and materialize a private permissive subset."""

import argparse
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import tarfile
import tempfile
import urllib.request


# This isolated project builds the real pinned Granite slangmosh, including its
# shaderc/glslang/SPIRV-Tools compiler. No PATH-provided shader binary is used.
TOOL_CMAKE = r'''cmake_minimum_required(VERSION 3.24)
project(IsleRdpShaderCompiler LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# These are archive snapshots, not the containing 35mmIsle Git checkout.
set(ENV{GIT_CEILING_DIRECTORIES} "${CMAKE_CURRENT_SOURCE_DIR}")
find_package(Threads REQUIRED)
function(add_granite_internal_lib name)
    add_library(${name} STATIC ${ARGN})
    target_link_libraries(${name} PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
endfunction()
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(SHADERC_SKIP_TESTS ON CACHE BOOL "" FORCE)
set(SHADERC_SKIP_EXAMPLES ON CACHE BOOL "" FORCE)
set(SHADERC_SKIP_INSTALL ON CACHE BOOL "" FORCE)
set(SHADERC_ENABLE_SHARED_CRT ON CACHE BOOL "" FORCE)
set(SHADERC_SKIP_COPYRIGHT_CHECK ON CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(SHADERC_ENABLE_WGSL_OUTPUT OFF CACHE BOOL "" FORCE)
set(SPIRV_SKIP_TESTS ON CACHE BOOL "" FORCE)
set(SPIRV_SKIP_EXECUTABLES ON CACHE BOOL "" FORCE)
set(SKIP_SPIRV_TOOLS_INSTALL ON CACHE BOOL "" FORCE)
set(SPIRV_HEADERS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
set(SPIRV_HEADERS_SKIP_EXAMPLES ON CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL ON CACHE BOOL "" FORCE)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(SPIRV_CHECK_CONTEXT OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_GLSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_MSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
set(SHADERC_THIRD_PARTY_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party" CACHE STRING "" FORCE)
set(SPIRV-Headers_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/spirv-headers" CACHE STRING "" FORCE)
add_subdirectory(third_party/shaderc EXCLUDE_FROM_ALL)
add_subdirectory(third_party/spirv-cross EXCLUDE_FROM_ALL)
add_library(granite-rapidjson INTERFACE)
target_include_directories(granite-rapidjson INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rapidjson/include")
add_library(granite-volk-headers INTERFACE)
target_include_directories(granite-volk-headers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/volk" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan-headers/include")
add_library(granite-volk STATIC third_party/volk/volk.c)
target_link_libraries(granite-volk PUBLIC granite-volk-headers PRIVATE ${CMAKE_DL_LIBS})
if(WIN32)
    target_compile_definitions(granite-volk PUBLIC VK_USE_PLATFORM_WIN32_KHR)
endif()
set(GRANITE_SHADER_COMPILER_OPTIMIZE ON)
set(GRANITE_VULKAN_SPIRV_CROSS ON)
set(GRANITE_VULKAN_SYSTEM_HANDLES OFF)
set(GRANITE_RENDERDOC_CAPTURE OFF)
set(GRANITE_VULKAN_DXGI_INTEROP OFF)
set(GRANITE_SHIPPING ON)
foreach(part util path threading compiler filesystem event application/global vulkan)
    add_subdirectory(Granite/${part})
endforeach()
add_executable(slangmosh Granite/slangmosh/slangmosh.cpp)
target_link_libraries(slangmosh PRIVATE granite-vulkan granite-compiler granite-filesystem
    granite-path granite-application-global-init granite-threading granite-rapidjson)
set_target_properties(slangmosh PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
foreach(config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set_target_properties(slangmosh PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${config} "${CMAKE_BINARY_DIR}/bin")
endforeach()
'''


def digest(data):
    return hashlib.sha256(data).hexdigest()


def acquire(record, cache):
    filename = cache / (record['name'] + '-' + record['commit'] + '.tar.gz')
    if filename.is_file():
        data = filename.read_bytes()
    else:
        url = 'https://codeload.github.com/{}/tar.gz/{}'.format(record['repository'], record['commit'])
        with urllib.request.urlopen(url, timeout=120) as response:
            data = response.read()
        if digest(data) != record['archive_sha256']:
            raise ValueError('download SHA-256 mismatch: ' + record['name'])
        filename.write_bytes(data)
    if digest(data) != record['archive_sha256']:
        raise ValueError('cached archive SHA-256 mismatch (remove this corrupt archive): ' + str(filename))
    return data


def unpack(data, destination):
    # Deliberately accept regular files/directories only; no archive path can
    # escape the private staging directory and no links can import other bytes.
    with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as archive:
        roots = set()
        for member in archive.getmembers():
            path = PurePosixPath(member.name)
            if path.is_absolute() or '..' in path.parts or not path.parts:
                raise ValueError('unsafe archive member: ' + member.name)
            roots.add(path.parts[0])
            target = destination.joinpath(*path.parts[1:])
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
            elif member.isfile():
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.extractfile(member) as source, target.open('wb') as output:
                    shutil.copyfileobj(source, output)
            else:
                raise ValueError('unsupported archive link/special member: ' + member.name)
        if len(roots) != 1:
            raise ValueError('archive must have exactly one source root')


def copy_file(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)

def publish_tree(source, target, generated=()):
    # Revalidate every input on configure without forcing an unchanged compiler
    # closure to rebuild. Only declared build outputs may survive outside input.
    target.mkdir(parents=True, exist_ok=True)
    if target.is_symlink():
        raise ValueError('private materialization root must not be a symlink')
    expected = {path.relative_to(source) for path in source.rglob('*')}
    for path in sorted(target.rglob('*'), key=lambda item: len(item.parts), reverse=True):
        if path.is_symlink():
            raise ValueError('unexpected symlink in private materialization: ' + str(path))
        relative = path.relative_to(target)
        if relative not in expected and relative.as_posix() not in generated:
            if path.is_dir():
                path.rmdir()
            else:
                path.unlink()
    for path in source.rglob('*'):
        destination = target / path.relative_to(source)
        if path.is_dir():
            destination.mkdir(parents=True, exist_ok=True)
        elif not destination.is_file() or destination.read_bytes() != path.read_bytes():
            copy_file(path, destination)



def adapt_compiler(compiler):
    # GCC 15 no longer supplies uint32_t through incidental standard includes.
    # Adapt only this exact pinned header in the private compiler snapshot.
    relative = 'third_party/glslang/SPIRV/SpvBuilder.h'
    path = compiler / relative
    original = path.read_bytes()
    original_hash = '9d9c01898c19b3b63d131af6dc1fa4e57e1cdc8be5a59e7d5e3aa40e6f7e0732'
    adapted_hash = 'af38df8079d72bb60672bc52e8658870f4907573f00ccda2700da9206953420f'
    if digest(original) != original_hash:
        raise ValueError('unexpected glslang SpvBuilder.h adaptation input')
    adapted = original.replace(b'#include <algorithm>\n',
                               b'#include <algorithm>\n#include <cstdint>\n', 1)
    if digest(adapted) != adapted_hash:
        raise ValueError('unexpected glslang SpvBuilder.h adaptation output')
    path.write_bytes(adapted)
    return {'path': relative, 'original_sha256': original_hash,
            'adapted_sha256': adapted_hash,
            'change': 'Declare uint32_t through its required cstdint header; no algorithm change'}


def adapt_granite_hash(compiler):
    relative = 'Granite/util/compile_time_hash.hpp'
    path = compiler / relative
    original = path.read_bytes()
    original_hash = '518bcd7edc90774fbc57d5a59ba26f553d696e8ebde496e6f5493e061c71efda'
    adapted_hash = '6f0066c44aec4107ad6e63cf891200d33a13955a5e51b9cb668a98628dca19a5'
    if digest(original) != original_hash:
        raise ValueError('unexpected Granite compile_time_hash.hpp adaptation input')
    adapted = original.replace(b'#pragma once\n',
                               b'#pragma once\n\n#include <cstddef>\n#include <cstdint>\n', 1)
    if digest(adapted) != adapted_hash:
        raise ValueError('unexpected Granite compile_time_hash.hpp adaptation output')
    path.write_bytes(adapted)
    return {'path': relative, 'original_sha256': original_hash,
            'adapted_sha256': adapted_hash,
            'change': 'Declare size_t and integer types through their required headers; no algorithm change'}


def renderer_work_completion_changes():
    # Adapt the pinned renderer to publish only accepted queue work and preserve
    # the first failed GPU operation while draining loans for safe teardown.
    return (
        ('vulkan/device.hpp',
         '7fe4c41e59ed06f905d9d3c2613c92966159f9d7cf1c6f7f687625ddd41b9521',
         'a4313cb9a2f2d923228415fcdb6d01d30932cf0ee60bf86794c999d108922e4e', (
             ('const VolkDeviceTable &get_device_table() const;',
              '''const VolkDeviceTable &get_device_table() const;
	struct WorkError
	{
		VkResult result;
		const char *operation;
	};
	WorkError get_work_error() const
	{
		const auto code = work_error.load(std::memory_order_acquire);
		const auto op = code & 7;
		return { VkResult((code - op) / 8), work_operation_name(WorkOperation(op)) };
	}
	void record_fence_wait_error(VkResult result)
	{
		record_work_error(result, WorkOperation::FenceWait);
	}'''),
             ('''const Context *ctx = nullptr;
	QueueInfo queue_info;''',
              '''const Context *ctx = nullptr;
	// Encode the operation together with VkResult, preserving the first fault.
	std::atomic<int64_t> work_error{0};
	bool queue_work_stopped = false; // Submission and frame retirement are serialized by the device lock.
	friend class QueryPool;
	friend class DeviceAllocator;
	enum class WorkOperation : int64_t { FenceWait, QueueSubmit, FenceAllocation, MemoryInvalidate, MemoryFlush };
	static const char *work_operation_name(WorkOperation op)
	{
		switch (op)
		{
		case WorkOperation::FenceWait: return "fence wait";
		case WorkOperation::QueueSubmit: return "queue submit";
		case WorkOperation::FenceAllocation: return "fence allocation";
		case WorkOperation::MemoryInvalidate: return "memory invalidate";
		case WorkOperation::MemoryFlush: return "memory flush";
		}
		return nullptr;
	}
	void record_work_error(VkResult result, WorkOperation op)
	{
		int64_t expected = 0;
		work_error.compare_exchange_strong(expected, int64_t(result) * 8 + int64_t(op),
		                                    std::memory_order_release, std::memory_order_relaxed);
	}
	QueueInfo queue_info;'''),
             ('\tVkResult submit_batches(Helper::BatchComposer &composer, VkQueue queue, VkFence fence,',
              '''	void stop_gpu_work(VkResult result, WorkOperation op);
	void drain_failed_gpu_work();
	bool can_submit_gpu_work();
	bool allocate_queue_fence(VkFence &fence);
	void discard_pending_semaphore_waits();
	void discard_queue_signals(InternalFence *fence, unsigned semaphore_count,
	                           Semaphore *semaphores, VkFence cleared_fence);
	VkResult submit_batches(Helper::BatchComposer &composer, VkQueue queue, VkFence fence,'''),
         )),
        ('vulkan/device.cpp',
         '80a14d1c63882cb8d1e1d71ed21b6644cdb840123056f37d6b671d0c2087e795',
         '930fe649d8cbad60c94db47466635a09b6edfe943bd2835ca9fd4d356e74b121', (
             ('#include "device.hpp"',
              '''#include "device.hpp"
#include <exception>'''),
             ('''	VK_ASSERT(!semaphore->is_proxy_timeline());

	LOCK();
	add_wait_semaphore_nolock''',
              '''	// A refused internal submit has no signal to wait on.
	if (!semaphore)
		return;
	VK_ASSERT(!semaphore->is_proxy_timeline());

	LOCK();
	add_wait_semaphore_nolock'''),
             ('''	InternalFence signalled_fence;

	if (fence || semaphore_count)''',
              '''	InternalFence signalled_fence = {};

	if (fence || semaphore_count)'''),
             ('''		query_pool.report();
	}

	decrement_frame_counter_nolock();''',
              '''		if (!queue_work_stopped)
			query_pool.report();
	}

	decrement_frame_counter_nolock();'''),
             ('''	uint64_t timeline_value = ++data.current_timeline;
	VkQueue queue = queue_info.queues[physical_type];
	frame().timeline_fences[physical_type] = data.current_timeline;

	// Add external wait semaphores.''',
              '''	VkFence cleared_fence = VK_NULL_HANDLE;
	if (fence && !ext.vk12_features.timelineSemaphore && !allocate_queue_fence(cleared_fence))
	{
		discard_pending_semaphore_waits();
		return;
	}
	const uint64_t timeline_value = data.current_timeline + 1;
	VkQueue queue = queue_info.queues[physical_type];

	// Add external wait semaphores.'''),
             ('''	if (result != VK_SUCCESS)
		LOGE("vkQueueSubmit2 failed (code: %d).\\n", int(result));

	if (!ext.vk12_features.timelineSemaphore)
		data.need_fence = true;
}

Fence Device::request_legacy_fence()''',
              '''	if (result != VK_SUCCESS)
	{
		discard_queue_signals(fence, semaphore_count, semaphores, cleared_fence);
		return;
	}
	if (external_semaphore)
		external_semaphore->signal_external();
	data.current_timeline = timeline_value;
	frame().timeline_fences[physical_type] = timeline_value;
	if (!ext.vk12_features.timelineSemaphore)
		data.need_fence = true;
}

Fence Device::request_legacy_fence()'''),
             ('''	submit_nolock(cmd, nullptr, 2, semaphores);
	semaphores[0]->set_internal_sync_object();''',
              '''	submit_nolock(cmd, nullptr, 2, semaphores);
	if (!semaphores[0])
		return;
	semaphores[0]->set_internal_sync_object();'''),
             ('''		external_semaphore->signal_external();
		composer.add_signal_semaphore(external_semaphore->get_semaphore(),''',
              '\t\tcomposer.add_signal_semaphore(external_semaphore->get_semaphore(),'),
             ('''VkResult Device::submit_batches(Helper::BatchComposer &composer, VkQueue queue, VkFence fence, int profiling_iteration)
{''',
              '''bool Device::allocate_queue_fence(VkFence &fence)
{
	const auto result = managers.fence.request_cleared_fence(fence);
	if (result == VK_SUCCESS)
		return true;
	stop_gpu_work(result, WorkOperation::FenceAllocation);
	return false;
}

void Device::discard_pending_semaphore_waits()
{
	auto &current = frame();
	current.destroyed_semaphores.insert(current.destroyed_semaphores.end(),
	                                    current.consumed_semaphores.begin(), current.consumed_semaphores.end());
	current.consumed_semaphores.clear();
}

void Device::stop_gpu_work(VkResult result, WorkOperation op)
{
	record_work_error(result, op);
	LOGE("Vulkan %s failed (VkResult %d).\\n", work_operation_name(op), int(result));
	drain_failed_gpu_work();
}

bool Device::can_submit_gpu_work()
{
	if (queue_work_stopped)
		return false;
	if (work_error.load(std::memory_order_acquire) == 0)
		return true;
	drain_failed_gpu_work();
	return false;
}

void Device::drain_failed_gpu_work()
{
	queue_work_stopped = true;
	// An earlier submission, including a legacy batch prefix, may be live.
	// Retire accepted work before permitting storage reuse or teardown.
	if (queue_lock_callback)
		queue_lock_callback();
	const auto idle = table->vkDeviceWaitIdle(device);
	if (queue_unlock_callback)
		queue_unlock_callback();
	if (idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST)
	{
		LOGE("Cannot retire accepted GPU work after failure (VkResult %d).\\n", int(idle));
		std::terminate();
	}
}

void Device::discard_queue_signals(InternalFence *fence, unsigned semaphore_count,
                                   Semaphore *semaphores, VkFence cleared_fence)
{
	if (fence)
		*fence = {};
	if (cleared_fence != VK_NULL_HANDLE)
		table->vkDestroyFence(device, cleared_fence, nullptr);
	for (unsigned i = 0; i < semaphore_count; i++)
	{
		semaphores[i]->set_internal_sync_object();
		semaphores[i].reset();
	}
}

VkResult Device::submit_batches(Helper::BatchComposer &composer, VkQueue queue, VkFence fence, int profiling_iteration)
{
	// The coherency worker can fail while we compose batches for this device.
	if (!can_submit_gpu_work())
		return get_work_error().result;'''),
             ('''	if (ImplementationQuirks::get().queue_wait_on_submission)
		table->vkQueueWaitIdle(queue);
	if (queue_unlock_callback)
		queue_unlock_callback();''',
              '''	if (result == VK_SUCCESS && ImplementationQuirks::get().queue_wait_on_submission)
		table->vkQueueWaitIdle(queue);
	if (queue_unlock_callback)
		queue_unlock_callback();
	if (result != VK_SUCCESS)
		stop_gpu_work(result, WorkOperation::QueueSubmit);'''),
             ('''	auto &submissions = frame().submissions[physical_type];

	if (submissions.empty())''',
              '''	auto &submissions = frame().submissions[physical_type];

	if (!can_submit_gpu_work())
	{
		submissions.clear();
		discard_pending_semaphore_waits();
		return;
	}

	if (submissions.empty())'''),
             ('''	uint64_t timeline_value = ++data.current_timeline;

	VkQueue queue = queue_info.queues[physical_type];
	frame().timeline_fences[physical_type] = data.current_timeline;''',
              '''	VkFence cleared_fence = VK_NULL_HANDLE;
	if (fence && !ext.vk12_features.timelineSemaphore && !allocate_queue_fence(cleared_fence))
	{
		submissions.clear();
		discard_pending_semaphore_waits();
		return;
	}
	const uint64_t timeline_value = data.current_timeline + 1;

	VkQueue queue = queue_info.queues[physical_type];
	const bool wsi_was_consumed = wsi.consumed;'''),
             ('''	if (result != VK_SUCCESS)
		LOGE("vkQueueSubmit2 failed (code: %d).\\n", int(result));
	submissions.clear();

	if (!ext.vk12_features.timelineSemaphore)
		data.need_fence = true;
}

void Device::flush_frame''',
              '''	submissions.clear();
	if (result != VK_SUCCESS)
	{
		discard_queue_signals(fence, semaphore_count, semaphores, cleared_fence);
		if (!wsi_was_consumed && wsi.consumed)
			wsi.release.reset();
		return;
	}
	if (external_semaphore)
		external_semaphore->signal_external();
	data.current_timeline = timeline_value;
	frame().timeline_fences[physical_type] = timeline_value;
	if (!ext.vk12_features.timelineSemaphore)
		data.need_fence = true;
}

void Device::flush_frame'''),
             ('''		for (auto &sem : data.wait_semaphores)
			table->vkDestroySemaphore(device, sem->consume(), nullptr);''',
              '''		for (auto &sem : data.wait_semaphores)
			if (sem->get_semaphore_type() == VK_SEMAPHORE_TYPE_BINARY)
				table->vkDestroySemaphore(device, sem->consume(), nullptr);'''),
             ('''	submit_nolock(cmd, nullptr, 0, nullptr);
	wait_idle_nolock();
	auto end_ts = Util::get_current_time_nsecs();''',
              '''	submit_nolock(cmd, nullptr, 0, nullptr);
	wait_idle_nolock();
	if (queue_work_stopped)
		return;
	auto end_ts = Util::get_current_time_nsecs();'''),
             ('''	if (device.get_device_features().vk12_features.timelineSemaphore && has_timeline)
	{''',
              '''	// The failure path already drained real work; speculative signals do not exist.
	if (!device.queue_work_stopped && device.get_device_features().vk12_features.timelineSemaphore && has_timeline)
	{'''),
             ('''		table.vkWaitForFences(vkdevice, wait_and_recycle_fences.size(), wait_and_recycle_fences.data(), VK_TRUE, UINT64_MAX);
		table.vkResetFences(vkdevice, wait_and_recycle_fences.size(), wait_and_recycle_fences.data());
		for (auto &fence : wait_and_recycle_fences)
			managers.fence.recycle_fence(fence);''',
              '''		if (!device.queue_work_stopped)
		{
			const auto result = table.vkWaitForFences(vkdevice, wait_and_recycle_fences.size(), wait_and_recycle_fences.data(), VK_TRUE, UINT64_MAX);
			if (result != VK_SUCCESS)
				device.stop_gpu_work(result, WorkOperation::FenceWait);
		}
		if (device.queue_work_stopped)
		{
			for (auto fence : wait_and_recycle_fences)
				table.vkDestroyFence(vkdevice, fence, nullptr);
		}
		else
		{
			table.vkResetFences(vkdevice, wait_and_recycle_fences.size(), wait_and_recycle_fences.data());
			for (auto &fence : wait_and_recycle_fences)
				managers.fence.recycle_fence(fence);
		}'''),
             ('''	for (auto &channel : debug_channels)
		device.parse_debug_channel(channel);''',
              '''	if (!device.queue_work_stopped)
		for (auto &channel : debug_channels)
			device.parse_debug_channel(channel);'''),
             ('''	for (auto &semaphore : recycled_semaphores)
		managers.semaphore.recycle(semaphore);''',
              '''	for (auto &semaphore : recycled_semaphores)
		if (device.queue_work_stopped)
			table.vkDestroySemaphore(vkdevice, semaphore, nullptr);
		else
			managers.semaphore.recycle(semaphore);'''),
             ('''			table.vkWaitSemaphores(vkdevice, &info, UINT64_MAX);
		}
	}

	// If we're using timeline semaphores''',
              '''			const auto result = table.vkWaitSemaphores(vkdevice, &info, UINT64_MAX);
			if (result != VK_SUCCESS)
				device.stop_gpu_work(result, WorkOperation::FenceWait);
		}
	}

	// If we're using timeline semaphores'''),
             ('''	VkFence cleared_fence = fence && !ext.vk12_features.timelineSemaphore ?
	                        managers.fence.request_cleared_fence() :
	                        VK_NULL_HANDLE;
	if (fence)
		fence->fence = cleared_fence;

	auto start_ts = write_calibrated_timestamp_nolock();''',
              '''	if (fence)
		fence->fence = cleared_fence;

	auto start_ts = write_calibrated_timestamp_nolock();'''),
             ('''	VkFence cleared_fence = fence && !ext.vk12_features.timelineSemaphore ?
	                        managers.fence.request_cleared_fence() :
	                        VK_NULL_HANDLE;

	if (fence)
		fence->fence = cleared_fence;''',
              '''	if (fence)
		fence->fence = cleared_fence;'''),
             ('''Fence Device::request_legacy_fence()
{
	VkFence fence = managers.fence.request_cleared_fence();
	return Fence(handle_pool.fences.allocate(this, fence));
}''',
              '''Fence Device::request_legacy_fence()
{
	VkFence fence = VK_NULL_HANDLE;
	const auto result = managers.fence.request_cleared_fence(fence);
	if (result != VK_SUCCESS)
	{
		// Granite's optional WSI caller requires a usable fence unconditionally.
		// That stack is not linked in the headless renderer.
		LOGE("Could not allocate Granite WSI fence (VkResult %d).\\n", int(result));
		std::terminate();
	}
	return Fence(handle_pool.fences.allocate(this, fence));
}'''),
             ('''	auto *words = static_cast<const DebugChannelInterface::Word *>(map_host_buffer(*channel.buffer, MEMORY_ACCESS_READ_BIT));

	size_t size''',
              '''	auto *words = static_cast<const DebugChannelInterface::Word *>(map_host_buffer(*channel.buffer, MEMORY_ACCESS_READ_BIT));
	if (!words)
		return;

	size_t size'''),
         )),
        ('vulkan/fence.cpp',
         '7c37b58f453201b0e6c9e7977e1e3c6ddee582e50166fe4c9718244f7bd7ed39',
         '18de2af7adff0a575614f2f49d002a354ef5e0e54f578840508e772680af7213', (
             ('''	if (observed_wait)
		return;

	if (timeline_value != 0)''',
              '''	if (observed_wait || (timeline_value == 0 && fence == VK_NULL_HANDLE))
		return;

	VkResult result;
	if (timeline_value != 0)'''),
             ('''		if (table.vkWaitSemaphores(device->get_device(), &info, UINT64_MAX) != VK_SUCCESS)
			LOGE("Failed to wait for timeline semaphore!\\n");
		else
			observed_wait = true;''',
              '\t\tresult = table.vkWaitSemaphores(device->get_device(), &info, UINT64_MAX);'),
             ('''		if (table.vkWaitForFences(device->get_device(), 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
			LOGE("Failed to wait for fence!\\n");
		else
			observed_wait = true;
	}
}''',
              '''		result = table.vkWaitForFences(device->get_device(), 1, &fence, VK_TRUE, UINT64_MAX);
	}
	if (result == VK_SUCCESS)
		observed_wait = true;
	else
	{
		device->record_fence_wait_error(result);
		LOGE("Failed to wait for GPU fence (VkResult %d).\\n", int(result));
	}
}'''),
             ('''	if (observed_wait)
		return true;

	if (timeline_value != 0)''',
              '''	if (observed_wait)
		return true;
	if (timeline_value == 0 && fence == VK_NULL_HANDLE)
		return false;

	if (timeline_value != 0)'''),
         )),
        ('vulkan/fence_manager.hpp',
         '6128491215d7e9ada28d10a5f8ac1c7c638b9198f315676ca9db51d3ca2c4635',
         '90b34c8e6e16bb48f15a4bca30a1ebec5d92e881597a81a20eeb71c444f948a6', (
             ('\tVkFence request_cleared_fence();',
              '\tVkResult request_cleared_fence(VkFence &fence);'),
         )),
        ('vulkan/fence_manager.cpp',
         '3fd737ddbbabcabd03ffaba19faaf197a4087e7f73fe0781c922b242e853ff38',
         'b8c139ff5c6599b2f02ef2e9918ab385be48b2657e607cdea1635e6eeac49210', (
             ('''VkFence FenceManager::request_cleared_fence()
{
	if (!fences.empty())
	{
		auto ret = fences.back();
		fences.pop_back();
		return ret;
	}
	else
	{
		VkFence fence;
		VkFenceCreateInfo info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
		table->vkCreateFence(device->get_device(), &info, nullptr, &fence);
		return fence;
	}
}''',
              '''VkResult FenceManager::request_cleared_fence(VkFence &fence)
{
	if (!fences.empty())
	{
		fence = fences.back();
		fences.pop_back();
		return VK_SUCCESS;
	}
	VkFenceCreateInfo info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	return table->vkCreateFence(device->get_device(), &info, nullptr, &fence);
}'''),
         )),
        ('vulkan/memory_allocator.cpp',
         'c1cb062d5a812e02ef2f6186a01a46236ececedfb7d439cf0375524d8869ddd5',
         'da62adfe6efb75b850d1651f51436bf5d6c388f9e9c9d781bbe07656daef7faa', (
             ('\t\ttable->vkInvalidateMappedMemoryRanges(device->get_device(), 1, &range);',
              '''		const auto result = table->vkInvalidateMappedMemoryRanges(device->get_device(), 1, &range);
		if (result != VK_SUCCESS)
		{
			device->record_work_error(result, Device::WorkOperation::MemoryInvalidate);
			return nullptr;
		}'''),
             ('\t\ttable->vkFlushMappedMemoryRanges(device->get_device(), 1, &range);',
              '''		const auto result = table->vkFlushMappedMemoryRanges(device->get_device(), 1, &range);
		if (result != VK_SUCCESS)
			device->record_work_error(result, Device::WorkOperation::MemoryFlush);'''),
         )),
        ('vulkan/query_pool.cpp',
         '10154ade5082079b37956dc643ebd5c83f99e5d958c20129ffa479847eaa4082',
         '963f6183667fb7151845263541ae9a00a880d7639b8ce30dfbf6ded99e0024b1', (
             ('''void QueryPool::begin()
{
	for''',
              '''void QueryPool::begin()
{
	// A rejected command buffer may contain timestamp queries that never ran.
	if (device->queue_work_stopped)
		return;
	for'''),
         )),
        ('parallel-rdp/rdp_device.hpp',
         '6476fab556ca84c6f02a0edb73b18e74b9eca232e9364de4b6c277452ff1250e',
         'bc147244aa705d7c441b8c43b70349f68eb6b9a9f13e4c805c200317e5479cc1', (
             ('\tvoid enqueue_command_inner(unsigned num_words, const uint32_t *words);',
              '''	void enqueue_command_inner(unsigned num_words, const uint32_t *words);
	bool dump_readback();'''),
         )),
        ('parallel-rdp/rdp_device.cpp',
         '6e30c62c5f992d7e1efa5c47cc024251caec7de0ed042caa63f311514f3165c0',
         '716ad1ec18f2c785c1696e1e562f8052ee1be60d67fafe86d41be8c597f06396', (
             ('''	if (work.src)
	{
		for (auto &copy : work.copies)
		{
			auto *mapped_data = static_cast<uint8_t *>(device->map_host_buffer(*work.src, MEMORY_ACCESS_READ_BIT, copy.src_offset, copy.size));
			auto *mapped_mask = static_cast<uint8_t *>(device->map_host_buffer(*work.src, MEMORY_ACCESS_READ_BIT, copy.mask_offset, copy.size));
			masked_memcpy(work.dst + copy.dst_offset, mapped_data, mapped_mask, copy.size);''',
              '''	if (work.src)
	{
		// Retire pending copies, but never read their GPU storage after a failed GPU operation.
		bool copy_ready = device->get_work_error().result == VK_SUCCESS;
		for (auto &copy : work.copies)
		{
			if (copy_ready)
			{
				auto *mapped_data = static_cast<uint8_t *>(device->map_host_buffer(*work.src, MEMORY_ACCESS_READ_BIT, copy.src_offset, copy.size));
				const auto *mapped_mask = mapped_data ? static_cast<uint8_t *>(device->map_host_buffer(
				    *work.src, MEMORY_ACCESS_READ_BIT, copy.mask_offset, copy.size)) : nullptr;
				copy_ready = mapped_mask && device->get_work_error().result == VK_SUCCESS;
				if (copy_ready)
					masked_memcpy(work.dst + copy.dst_offset, mapped_data, mapped_mask, copy.size);
			}'''),
             ('''	if (dump_writer && !dump_in_command_list)
	{
		wait_for_timeline(signal_timeline());
		dump_writer->flush_dram(begin_read_rdram(), rdram_size);
		dump_writer->flush_hidden_dram(begin_read_hidden_rdram(), hidden_rdram->get_create_info().size);
		dump_in_command_list = true;
	}''',
              '''	if (dump_writer && !dump_in_command_list)
	{
		wait_for_timeline(signal_timeline());
		if (dump_readback())
			dump_in_command_list = true;
		else
			dump_writer.reset();
	}'''),
             ('''	if (dump_writer)
	{
		uint32_t cmd_id = (words[0] >> 24) & 63;''',
              '''	if (dump_writer && device.get_work_error().result == VK_SUCCESS)
	{
		uint32_t cmd_id = (words[0] >> 24) & 63;'''),
             ('''		wait_for_timeline(signal_timeline());
		dump_writer->flush_dram(begin_read_rdram(), rdram_size);
		dump_writer->flush_hidden_dram(begin_read_hidden_rdram(), hidden_rdram->get_create_info().size);
		dump_writer->end_frame();''',
              '''		wait_for_timeline(signal_timeline());
		if (!dump_readback())
		{
			dump_writer.reset();
			return {};
		}
		dump_writer->end_frame();'''),
             ('''	auto scanout = vi.scanout(target_layout, opts, renderer.get_scaling_factor());
	return scanout;''',
              '''	if (device.get_work_error().result != VK_SUCCESS)
		return {};
	return vi.scanout(target_layout, opts, renderer.get_scaling_factor());'''),
             ('''	width = scanout.width;
	height = scanout.height;
	colors.resize(width * height);

	scanout.fence->wait();
	memcpy(colors.data(), device.map_host_buffer(*scanout.buffer, Vulkan::MEMORY_ACCESS_READ_BIT),
	       width * height * sizeof(uint32_t));''',
              '''	scanout.fence->wait();
	const auto *source = device.get_work_error().result == VK_SUCCESS ?
	                     device.map_host_buffer(*scanout.buffer, Vulkan::MEMORY_ACCESS_READ_BIT) : nullptr;
	if (!source)
	{
		width = 0;
		height = 0;
		colors.clear();
		return;
	}

	width = scanout.width;
	height = scanout.height;
	colors.resize(width * height);
	memcpy(colors.data(), source, width * height * sizeof(uint32_t));'''),
             ('''void CommandProcessor::enqueue_command(unsigned num_words, const uint32_t *words)
{''',
              '''bool CommandProcessor::dump_readback()
{
	if (device.get_work_error().result != VK_SUCCESS)
		return false;
	const auto *data = begin_read_rdram();
	const auto *hidden = data ? begin_read_hidden_rdram() : nullptr;
	if (!hidden || device.get_work_error().result != VK_SUCCESS)
		return false;

	dump_writer->flush_dram(data, rdram_size);
	dump_writer->flush_hidden_dram(hidden, hidden_rdram->get_create_info().size);
	return true;
}

void CommandProcessor::enqueue_command(unsigned num_words, const uint32_t *words)
{'''),
         )),
    )

def adapt_renderer_work_completion(renderer):
    for relative, original_hash, adapted_hash, replacements in renderer_work_completion_changes():
        path = renderer / relative
        source = path.read_bytes()
        if digest(source) != original_hash:
            raise ValueError('unexpected GPU completion adaptation input: ' + relative)
        for old, new in replacements:
            old = old.encode('utf-8')
            if source.count(old) != 1:
                raise ValueError('unexpected GPU completion adaptation extent: ' + relative)
            source = source.replace(old, new.encode('utf-8'))
        if digest(source) != adapted_hash:
            raise ValueError('unexpected GPU completion adaptation output: ' + relative)
        path.write_bytes(source)
        yield {'tree': 'renderer', 'path': relative, 'original_sha256': original_hash,
               'adapted_sha256': adapted_hash,
               'change': 'Publish only accepted GPU work; preserve queue and fence failures before CPU copies'}


def prepare(manifest_path, output):
    manifest_data = manifest_path.read_bytes()
    manifest = json.loads(manifest_data)
    required = {'parallel-rdp', 'Granite', 'volk', 'vulkan-headers', 'shaderc',
                'glslang', 'spirv-tools', 'spirv-headers', 'spirv-cross', 'rapidjson'}
    records = manifest['dependencies']
    if manifest['schema_version'] != 1 or {r['name'] for r in records} != required or len(records) != len(required):
        raise ValueError('unsupported/incomplete RDP dependency manifest')
    for record in records:
        if (re.fullmatch(r'[0-9a-f]{40}', record['commit']) is None or
                re.fullmatch(r'[0-9a-f]{64}', record['archive_sha256']) is None or
                re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', record['repository']) is None):
            raise ValueError('floating/invalid dependency identity')
    output.mkdir(parents=True, exist_ok=True)
    cache = output / 'archives'
    cache.mkdir(exist_ok=True)
    # Always rematerialize committed, digest-checked bytes. Never trust a prior
    # mutable extraction or an arbitrary source-directory override.
    with tempfile.TemporaryDirectory(prefix='staging-', dir=output) as temporary:
        staging = Path(temporary)
        sources = {}
        for record in records:
            root = staging / record['name']
            root.mkdir()
            unpack(acquire(record, cache), root)
            sources[record['name']] = root
        renderer = staging / 'renderer-output'
        rdp = sources['parallel-rdp']
        granite = sources['Granite']
        for pattern in ('*.cpp', '*.hpp', 'shaders/*.comp', 'shaders/*.vert',
                        'shaders/*.frag', 'shaders/*.h', 'shaders/*.json'):
            for source in (rdp / 'parallel-rdp').glob(pattern):
                copy_file(source, renderer / 'parallel-rdp' / source.relative_to(rdp / 'parallel-rdp'))
        copy_file(granite / 'assets/shaders/inc/debug_channel.h',
                  renderer / 'Granite/assets/shaders/inc/debug_channel.h')
        for source in (granite / 'vulkan').iterdir():
            if source.suffix in ('.cpp', '.hpp') and not source.name.startswith('wsi_dxgi.'):
                copy_file(source, renderer / 'vulkan' / source.name)
        for source in (granite / 'vulkan' / 'texture').glob('texture_format.*'):
            copy_file(source, renderer / 'vulkan' / 'texture' / source.name)
        util = ('aligned_alloc', 'arena_allocator', 'timer', 'logging', 'timeline_trace_file',
                'thread_name', 'thread_id', 'environment')
        for name in util:
            for suffix in ('.cpp', '.hpp'):
                copy_file(granite / 'util' / (name + suffix), renderer / 'util' / (name + suffix))
        for name in ('bitops', 'enum_cast', 'hash', 'intrusive', 'intrusive_hash_map',
                     'intrusive_list', 'object_pool', 'read_write_lock', 'small_vector',
                     'stack_allocator', 'temporary_hashmap', 'dynamic_array'):
            copy_file(granite / 'util' / (name + '.hpp'), renderer / 'util' / (name + '.hpp'))
        for name in ('volk.c', 'volk.h'):
            copy_file(sources['volk'] / name, renderer / 'volk' / name)
        shutil.copytree(sources['vulkan-headers'] / 'include', renderer / 'vulkan-headers' / 'include')
        copy_file(rdp / 'LICENSE', renderer / 'LICENSE')
        copy_file(rdp / 'parallel-rdp' / 'config.mk', renderer / 'config.mk')
        compiler = staging / 'compiler-output'
        for part in ('util', 'path', 'threading', 'compiler', 'filesystem', 'event',
                     'application/global', 'vulkan', 'slangmosh'):
            shutil.copytree(granite / part, compiler / 'Granite' / part)
        copy_file(granite / 'LICENSE', compiler / 'Granite' / 'LICENSE')
        for name in required - {'parallel-rdp', 'Granite'}:
            shutil.copytree(sources[name], compiler / 'third_party' / name)
        (compiler / 'CMakeLists.txt').write_text(TOOL_CMAKE, encoding='utf-8')
        copy_file(granite / 'third_party' / 'rapidjson_wrapper.hpp', compiler / 'third_party' / 'rapidjson_wrapper.hpp')
        adaptations = [adapt_compiler(compiler), adapt_granite_hash(compiler),
                       *adapt_renderer_work_completion(renderer)]
        notices = staging / 'notices-output'
        for name, root in sources.items():
            for source in root.rglob('*'):
                lower = source.name.lower()
                in_license_directory = any(part.lower() in ('licenses', 'license') for part in source.relative_to(root).parts[:-1])
                if source.is_file() and (in_license_directory or lower.startswith(('license', 'copying', 'copyright', 'notice')) or lower.endswith('.license')):
                    copy_file(source, notices / name / source.relative_to(root))
        # Header-embedded notices stay verbatim in every selected source file.
        # These complete upstream notices accompany both runtime and build tools.
        for name, source in (('renderer', renderer), ('compiler', compiler), ('notices', notices)):
            generated = ('parallel-rdp/shaders/slangmosh.hpp',) if name == 'renderer' else ()
            publish_tree(source, output / name, generated)
    evidence = {'schema_version': 1, 'manifest_sha256': digest(manifest_data),
                'generator_sha256': digest(Path(__file__).read_bytes()),
                'dependencies': records, 'adaptations': adaptations,
                'shader_command': 'slangmosh --strip -O --namespace RDP parallel-rdp/shaders/slangmosh.json --output parallel-rdp/shaders/slangmosh.hpp',
                'scope': manifest['scope'], 'runtime_system_inputs': 'Vulkan loader and ICD/driver are external, reported at execution; no validation/performance claim from preparation'}
    (output / 'provenance.json').write_text(json.dumps(evidence, indent=2) + '\n', encoding='utf-8')
    print('Prepared exact renderer subset, compiler closure and notices at ' + str(output))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        prepare(args.manifest, args.output)
    except (OSError, ValueError, KeyError, TypeError, tarfile.TarError) as error:
        parser.exit(1, 'Pinned RDP preparation failed: %s\n' % error)


if __name__ == '__main__':
    main()
