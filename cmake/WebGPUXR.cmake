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
        # Match the SteamVR instance cap even on Vulkan 1.3+ physical devices.
        string(REPLACE "lang_version: match self.phd_capabilities.device_api_version {" "lang_version: match self.phd_capabilities.device_api_version.min(vk::API_VERSION_1_2) {" rust "${rust}")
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
# A render-pass key distinguishes ordinary passes from the native XR attachment.
# Only the two-target world pass opts in. Shadow, UI and post passes stay full rate.
set(vk_src "${canis_xr_hal_SOURCE_DIR}/src/vulkan")
set(vk_dst "${xr_src}/hal/src/vulkan")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/rates.rs" rates)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/rates.rs")
function(xr_replace before after)
    string(FIND "${rust}" "${before}" pos)
    if(pos LESS 0)
        message(FATAL_ERROR "Missing pinned wgpu XR hook: ${before}")
    endif()
    string(REPLACE "${before}" "${after}" rust "${rust}")
    set(rust "${rust}" PARENT_SCOPE)
endfunction()
file(READ "${vk_src}/mod.rs" rust)
xr_replace("struct RenderPassKey {" "struct RenderPassKey {
    rate: bool,")
xr_replace("framebuffers: FastHashMap<FramebufferKey," "rate_map: RateMap,
    framebuffers: FastHashMap<FramebufferKey,")
xr_replace("for (_, view) in self.temp_texture_views.drain()" "unsafe { self.rate_map.free(&self.device.raw); }
        for (_, view) in self.temp_texture_views.drain()")
file(CONFIGURE OUTPUT "${vk_dst}/mod.rs" CONTENT "${rust}\n${rates}" @ONLY)
file(READ "${vk_src}/device.rs" rust)
xr_replace("framebuffers: Default::default()," "rate_map: Default::default(),
            framebuffers: Default::default(),")
xr_replace("ref colors,
                    ref depth_stencil," "rate, ref colors,
                    ref depth_stencil,")
xr_replace("let vk_subpasses = [{" "if rate {
                    let pass = self.rate_pass(&vk_attachments, &color_refs, ds_ref.unwrap(), multiview_mask.map_or(0, |v|v.get()))?;
                    return Ok(*e.insert(pass));
                }
                let vk_subpasses = [{")
xr_replace("let raw_pass = self.shared.make_render_pass(compatible_rp_key)?;" "let rate = super::CANIS_XR.get().1 && compatible_rp_key.colors.len()==2 && compatible_rp_key.depth_stencil.is_some();
        compatible_rp_key.rate = rate;
        let raw_pass = self.shared.make_render_pass(compatible_rp_key)?;")
xr_replace("let vk_infos = [{
            vk::GraphicsPipelineCreateInfo::default()" "let mut shading = vk::PipelineFragmentShadingRateStateCreateInfoKHR::default()
            .fragment_size(vk::Extent2D { width:1, height:1 })
            .combiner_ops([vk::FragmentShadingRateCombinerOpKHR::KEEP,
                if vk_attachments.iter().any(|a| a.blend_enable != 0) {
                    vk::FragmentShadingRateCombinerOpKHR::KEEP
                } else { vk::FragmentShadingRateCombinerOpKHR::REPLACE }]);
        let vk_infos = [{
            let pipeline = vk::GraphicsPipelineCreateInfo::default()")
xr_replace(".render_pass(raw_pass)
        }];" ".render_pass(raw_pass);
            if rate { pipeline.push_next(&mut shading) } else { pipeline }
        }];")
file(CONFIGURE OUTPUT "${vk_dst}/device.rs" CONTENT "${rust}" @ONLY)
file(READ "${vk_src}/command.rs" rust)
xr_replace("let mut rp_key = super::RenderPassKey {" "let rate = super::CANIS_XR.get().1 && desc.color_attachments.len()==2 && desc.depth_stencil_attachment.is_some();
        let mut rp_key = super::RenderPassKey {
            rate,")
xr_replace("let raw_pass = self.device.make_render_pass(rp_key).unwrap();" "if rate {
            let view = unsafe { self.rate_map.prepare(&self.device,self.active,desc.extent.width,desc.extent.height)? };
            fb_key.attachment_views.push(view);
        }
        let raw_pass = self.device.make_render_pass(rp_key)?;")
file(CONFIGURE OUTPUT "${vk_dst}/command.rs" CONTENT "${rust}" @ONLY)
foreach(part src ffi)
    file(COPY "${canis_xr_native_SOURCE_DIR}/${part}" DESTINATION "${xr_src}" PATTERN "lib.rs" EXCLUDE)
endforeach()
configure_file("${canis_xr_native_SOURCE_DIR}/build.rs" "${xr_src}/build.rs" COPYONLY)
configure_file("${WGPU_ROOT}/include/webgpu/webgpu.h" "${xr_src}/ffi/webgpu-headers/webgpu.h" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/tools/xr/interop.rs" "${xr_src}/src/interop.rs" COPYONLY)
file(READ "${canis_xr_native_SOURCE_DIR}/src/lib.rs" source)
set(rust "${source}")
xr_replace("multiview_mask: None," "multiview_mask: core::num::NonZeroU32::new(if hal::vulkan::CANIS_XR.get().0 {3} else {0}),")
# Render bundles must match the same two-view mask as the render pass and pipeline.
xr_replace("multiview: None," "multiview: core::num::NonZeroU32::new(if hal::vulkan::CANIS_XR.get().0 {3} else {0}),")
xr_replace("let result = context.adapter_request_device(adapter_id, &desc, None, None);" "let mut desc=desc;
    if adapter_limits.max_multiview_view_count>=2 && context.adapter_features(adapter_id).contains(wgt::Features::MULTIVIEW) {
        desc.required_features |= wgt::Features::MULTIVIEW;
        desc.required_limits.max_multiview_view_count = 2;
    }
    let result = context.adapter_request_device(adapter_id, &desc, None, None);")
set(source "${rust}")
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

# Naga applies explicit offsets to a mutable VertexOutput local. Construct
# the return value directly for Vulkan 1.2, leaving vendored ImGui intact.
set(imgui_backend "${CMAKE_CURRENT_SOURCE_DIR}/../external/imgui/backends/imgui_impl_wgpu.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${imgui_backend}")
file(READ "${imgui_backend}" backend)
string(REPLACE "    var out: VertexOutput;
    out.position = uniforms.mvp * vec4<f32>(in.position, 0.0, 1.0);
    out.color = in.color;
    out.uv = in.uv;
    return out;" "    return VertexOutput(uniforms.mvp * vec4<f32>(in.position, 0.0, 1.0), in.color, in.uv);" backend "${backend}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/CanisImGuiXR.inl" CONTENT "${backend}" @ONLY)
set_property(SOURCE tools/webgpu/EditorGPU.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
