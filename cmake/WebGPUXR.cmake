# wgpu-native's public ABI cannot import VkImage. Build the matching pinned
# sources with a narrow HAL extension only for Vulkan headset builds.
set(_xr_default OFF)
if(CANIS_ENABLE_OPENXR)
    find_program(CANIS_CARGO cargo)
    if(CANIS_CARGO)
        set(_xr_default ON)
    else()
        message(STATUS "Cargo unavailable. Using the legacy OpenXR transfer path.")
    endif()
endif()
include(CMakeDependentOption)
cmake_dependent_option(CANIS_XR_VULKAN "Submit WebGPU directly to Vulkan OpenXR swapchains"
    ${_xr_default} "CANIS_ENABLE_OPENXR" OFF)
if(NOT CANIS_XR_VULKAN)
    return()
endif()
find_program(CANIS_CARGO cargo REQUIRED)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
include(FetchContent)
FetchContent_Declare(canis_xr_headers
    URL https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.4.321
    URL_HASH SHA256=7c1874f9186d9e7d5245e279cdccaa77a66ed8f52871b428630aeb771dc7623c
    SOURCE_SUBDIR unused)
FetchContent_Declare(canis_xr_native
    URL https://codeload.github.com/gfx-rs/wgpu-native/tar.gz/refs/tags/v29.0.1.1
    URL_HASH SHA256=6008651e1d10022d4ded15b69405b4ba88577be5d623938ba98ad241b2cbf818
    SOURCE_SUBDIR unused)
FetchContent_Declare(canis_xr_hal
    URL https://static.crates.io/crates/wgpu-hal/wgpu-hal-29.0.3.crate
    URL_HASH SHA256=31f8e1a9e7a8512f276f7c62e018c7fa8d60954303fed2e5750114332049193f
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(canis_xr_headers canis_xr_native canis_xr_hal)
set(xr_src "${CMAKE_CURRENT_BINARY_DIR}/xr-native")
# SteamVR asks for external memory and semaphore extensions even on Vulkan
# versions that promote them to core. Request supported names before creating
# either object. Keep the runtime-specific validation in canis_vulkan_device.
file(COPY "${canis_xr_hal_SOURCE_DIR}/" DESTINATION "${xr_src}/hal"
    PATTERN "vulkan/mod.rs" EXCLUDE PATTERN "vulkan/device.rs" EXCLUDE PATTERN "vulkan/command.rs" EXCLUDE
    PATTERN "vulkan/adapter.rs" EXCLUDE PATTERN "vulkan/instance.rs" EXCLUDE)
function(canis_enable_xr_extensions file anchor)
    file(READ "${canis_xr_hal_SOURCE_DIR}/src/vulkan/${file}.rs" rust)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/${file}.rs" additions)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/${file}.rs")
    string(FIND "${rust}" "${anchor}" pos)
    if(pos LESS 0)
        message(FATAL_ERROR "Missing Vulkan extension hook in ${file}")
    endif()
    string(REPLACE "${anchor}" "${additions}\n        ${anchor}" rust "${rust}")
    if(file STREQUAL "adapter")
        string(REPLACE "let info = enabled_phd_features.add_to_device_create(pre_info);" "let pre_info = if enabled_extensions.contains(&vrs_name) {
            pre_info.push_next(&mut vrs_request)
        } else { pre_info };
        let info = enabled_phd_features.add_to_device_create(pre_info);" rust "${rust}")
    elseif(file STREQUAL "instance")
        # SteamVR caps XR_KHR_vulkan_enable at Vulkan 1.2. Match both the
        # instance creation request and HAL's advertised API version.
        string(REPLACE "Ok(Some(version)) => version," "Ok(Some(version)) => version.min(vk::API_VERSION_1_2)," rust "${rust}")
        string(REPLACE "vk::API_VERSION_1_3" "instance_api_version" rust "${rust}")
    endif()
    file(CONFIGURE OUTPUT "${xr_src}/hal/src/vulkan/${file}.rs" CONTENT "${rust}" @ONLY)
endfunction()
canis_enable_xr_extensions(instance "// Only keep available extensions.")
canis_enable_xr_extensions(adapter "let mut enabled_phd_features = self.physical_device_features(&enabled_extensions, features);")
# The pinned HAL has no public dynamic shading-rate command. Set the default
# for every render pass and change rate alongside explicitly scoped scissors.
set(vk_src "${canis_xr_hal_SOURCE_DIR}/src/vulkan")
set(vk_dst "${xr_src}/hal/src/vulkan")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/rates.rs" rates)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/rates.rs")
file(READ "${vk_src}/mod.rs" rust)
file(CONFIGURE OUTPUT "${vk_dst}/mod.rs" CONTENT "${rust}\n${rates}" @ONLY)
file(READ "${vk_src}/device.rs" rust)
string(REPLACE "let dynamic_states = [" "let mut dynamic_states = alloc::vec![" rust "${rust}")
string(REPLACE "let mut compatible_rp_key =" "if self.shared.enabled_extensions.contains(&c\"VK_KHR_fragment_shading_rate\") {
            dynamic_states.push(vk::DynamicState::FRAGMENT_SHADING_RATE_KHR);
        }
        let mut compatible_rp_key =" rust "${rust}")
file(CONFIGURE OUTPUT "${vk_dst}/device.rs" CONTENT "${rust}" @ONLY)
file(READ "${vk_src}/command.rs" rust)
string(REPLACE "self.bind_point = vk::PipelineBindPoint::GRAPHICS;" "unsafe { self.canis_rate(None) };
        self.bind_point = vk::PipelineBindPoint::GRAPHICS;" rust "${rust}")
string(REPLACE "let vk_scissors = [vk::Rect2D" "unsafe { self.canis_rate(Some(rect)) };
        let vk_scissors = [vk::Rect2D" rust "${rust}")
file(CONFIGURE OUTPUT "${vk_dst}/command.rs" CONTENT "${rust}" @ONLY)
foreach(part src ffi)
    file(COPY "${canis_xr_native_SOURCE_DIR}/${part}" DESTINATION "${xr_src}" PATTERN "lib.rs" EXCLUDE)
endforeach()
configure_file("${canis_xr_native_SOURCE_DIR}/build.rs" "${xr_src}/build.rs" COPYONLY)
configure_file("${WGPU_ROOT}/include/webgpu/webgpu.h" "${xr_src}/ffi/webgpu-headers/webgpu.h" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/interop.rs" "${xr_src}/src/interop.rs" COPYONLY)
file(READ "${canis_xr_native_SOURCE_DIR}/src/lib.rs" source)
file(CONFIGURE OUTPUT "${xr_src}/src/lib.rs" CONTENT "${source}\ninclude!(\"interop.rs\");\n")
file(READ "${canis_xr_native_SOURCE_DIR}/Cargo.toml" manifest)
file(CONFIGURE OUTPUT "${xr_src}/Cargo.toml" CONTENT "${manifest}\n[dependencies.ash]\nversion = \"0.38\"\ndefault-features = false\n[patch.crates-io]\nwgpu-hal = { path = \"hal\" }\n")
file(READ "${canis_xr_native_SOURCE_DIR}/Cargo.lock" lock)
string(REPLACE "dependencies = [\n \"bindgen\",\n \"bitflags\",\n \"log\"," "dependencies = [\n \"ash\",\n \"bindgen\",\n \"bitflags\",\n \"log\"," lock "${lock}")
string(REPLACE "source = \"registry+https://github.com/rust-lang/crates.io-index\"\nchecksum = \"31f8e1a9e7a8512f276f7c62e018c7fa8d60954303fed2e5750114332049193f\"\n" "" lock "${lock}")
file(CONFIGURE OUTPUT "${xr_src}/Cargo.lock" CONTENT "${lock}")
set(xr_lib "${xr_src}/target/release")
set(WGPU_LIBRARY "${xr_lib}/libwgpu_native.so")
if(WIN32)
    set(WGPU_LIBRARY "${xr_lib}/wgpu_native.dll.lib")
    set(CANIS_XR_DLL "${xr_lib}/wgpu_native.dll")
endif()
add_custom_command(OUTPUT "${WGPU_LIBRARY}"
    COMMAND "${CANIS_CARGO}" build --target-dir "${xr_src}/target" --locked --release --no-default-features --features vulkan,wgsl
    WORKING_DIRECTORY "${xr_src}" DEPENDS "${xr_src}/src/interop.rs" "${xr_src}/src/lib.rs"
    "${xr_src}/hal/src/vulkan/instance.rs" "${xr_src}/hal/src/vulkan/adapter.rs"
    "${vk_dst}/mod.rs" "${vk_dst}/device.rs" "${vk_dst}/command.rs" VERBATIM)
add_custom_target(CanisXRNative DEPENDS "${WGPU_LIBRARY}")
add_dependencies(CanisEngine CanisXRNative)
target_compile_definitions(CanisEngine PRIVATE CANIS_XR_VULKAN=1)
target_include_directories(CanisEngine PRIVATE "${canis_xr_headers_SOURCE_DIR}/include")
if(TARGET CanisXRPlayerFixture)
    target_compile_definitions(CanisXRPlayerFixture PRIVATE CANIS_XR_VULKAN=1)
    target_include_directories(CanisXRPlayerFixture PRIVATE "${canis_xr_headers_SOURCE_DIR}/include")
    find_library(CANIS_VULKAN_LOADER NAMES vulkan libvulkan.so.1 REQUIRED)
    target_link_libraries(CanisXRPlayerFixture PRIVATE "${CANIS_VULKAN_LOADER}")
endif()
