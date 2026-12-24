// Compiled inside the pinned wgpu-native crate. Only the HAL owns the device.
// The XR runtime retains ownership of every borrowed VkImage.
use ash::vk::{Handle, Image};

#[no_mangle]
pub unsafe extern "C" fn canis_vulkan_device(
    device: native::WGPUDevice,
    out: *mut u64,
    instance_ext: *const std::ffi::c_char,
    device_ext: *const std::ffi::c_char,
) -> bool {
    let Some(d) = device.as_ref() else {
        return false;
    };
    let Some(vk) = d.context.device_as_hal::<hal::api::Vulkan>(d.id) else {
        return false;
    };
    let instance = vk.shared_instance();
    let values = [
        instance.raw_instance().handle().as_raw(),
        vk.raw_physical_device().as_raw(),
        vk.raw_device().handle().as_raw(),
        vk.queue_family_index() as u64,
        vk.queue_index() as u64,
        instance.instance_api_version() as u64,
    ];
    out.copy_from_nonoverlapping(values.as_ptr(), values.len());
    for (required, enabled) in [
        (instance_ext, instance.extensions()),
        (device_ext, vk.enabled_device_extensions()),
    ] {
        let names = std::ffi::CStr::from_ptr(required).to_bytes();
        for name in names.split(|&b| b == b' ').filter(|s| !s.is_empty()) {
            if !enabled.iter().any(|s| s.to_bytes() == name) {
                return false;
            }
        }
    }
    true
}

#[no_mangle]
pub unsafe extern "C" fn canis_import_eye(
    device: native::WGPUDevice,
    image: u64,
    width: u32,
    height: u32,
    bgra: bool,
) -> native::WGPUTexture {
    let d = &*device;
    let format = if bgra {
        native::WGPUTextureFormat_BGRA8UnormSrgb
    } else {
        native::WGPUTextureFormat_RGBA8UnormSrgb
    };
    let size = wgt::Extent3d {
        width,
        height,
        depth_or_array_layers: 1,
    };
    let desc = wgt::TextureDescriptor {
        label: None,
        size,
        mip_level_count: 1,
        sample_count: 1,
        dimension: wgt::TextureDimension::D2,
        format: conv::map_texture_format(format).unwrap(),
        usage: wgt::TextureUsages::RENDER_ATTACHMENT,
        view_formats: Vec::new(),
    };
    let texture = {
        let Some(vk) = d.context.device_as_hal::<hal::api::Vulkan>(d.id) else {
            return std::ptr::null();
        };
        let raw = hal::TextureDescriptor {
            label: None,
            size,
            mip_level_count: 1,
            sample_count: 1,
            dimension: desc.dimension,
            format: desc.format,
            usage: wgt::TextureUses::COLOR_TARGET,
            memory_flags: hal::MemoryFlags::empty(),
            view_formats: Vec::new(),
        };
        vk.texture_from_raw(
            Image::from_raw(image),
            &raw,
            Some(Box::new(|| {})),
            hal::vulkan::TextureMemory::External,
        )
    };
    let (id, error) = d
        .context
        .create_texture_from_hal(Box::new(texture), d.id, &desc, None);
    if error.is_some() {
        d.context.texture_drop(id);
        return std::ptr::null();
    }
    Arc::into_raw(Arc::new(WGPUTextureImpl {
        context: d.context.clone(),
        id,
        error_sink: d.error_sink.clone(),
        surface_id: None,
        has_surface_presented: Arc::default(),
        data: TextureData {
            usage: native::WGPUTextureUsage_RenderAttachment,
            dimension: native::WGPUTextureDimension_2D,
            size: native::WGPUExtent3D {
                width,
                height,
                depthOrArrayLayers: 1,
            },
            format,
            mip_level_count: 1,
            sample_count: 1,
        },
    }))
}

#[no_mangle]
pub unsafe extern "C" fn canis_vrs_supported(device: native::WGPUDevice) -> bool {
    let Some(d) = device.as_ref() else { return false };
    let Some(vk) = d.context.device_as_hal::<hal::api::Vulkan>(d.id) else { return false };
    vk.enabled_device_extensions().contains(&c"VK_KHR_fragment_shading_rate")
}

#[no_mangle]
pub unsafe extern "C" fn canis_multiview_supported(device: native::WGPUDevice) -> bool {
    let Some(d) = device.as_ref() else {return false};
    d.context.device_features(d.id).contains(wgt::Features::MULTIVIEW)
        && d.context.device_limits(d.id).max_multiview_view_count >= 2
}

#[no_mangle]
pub unsafe extern "C" fn canis_xr_pass(stereo:bool, rates:bool, centers:*const [f32;4]) -> u32 {
    hal::vulkan::CANIS_XR.set((stereo,rates,centers.as_ref().copied().unwrap_or([-1.;4])));
    hal::vulkan::CANIS_MAPS.replace(0)
}
