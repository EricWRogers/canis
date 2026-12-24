        for name in [
            c"VK_KHR_external_memory",
            c"VK_KHR_external_semaphore",
            c"VK_KHR_timeline_semaphore",
            c"VK_KHR_dedicated_allocation",
            c"VK_KHR_get_memory_requirements2",
            c"VK_KHR_image_format_list",
            #[cfg(target_os = "linux")]
            c"VK_KHR_external_memory_fd",
            #[cfg(target_os = "linux")]
            c"VK_KHR_external_semaphore_fd",
            #[cfg(windows)]
            c"VK_KHR_external_memory_win32",
            #[cfg(windows)]
            c"VK_KHR_external_semaphore_win32",
        ] {
            if self.phd_capabilities.supports_extension(name) && !enabled_extensions.contains(&name) {
                enabled_extensions.push(name);
            }
        }
        // Only advertise VRS when every rate used by the eye pass is supported.
        let vrs_name = c"VK_KHR_fragment_shading_rate";
        let mut vrs = vk::PhysicalDeviceFragmentShadingRateFeaturesKHR::default();
        if self.phd_capabilities.supports_extension(vrs_name)
            && self.instance.instance_api_version >= vk::API_VERSION_1_2
            && self.phd_capabilities.properties.api_version >= vk::API_VERSION_1_2
        {
            let mut query = vk::PhysicalDeviceFeatures2::default().push_next(&mut vrs);
            unsafe { self.instance.raw.get_physical_device_features2(self.raw, &mut query) };
            let mut rates = [vk::PhysicalDeviceFragmentShadingRateKHR::default(); 32];
            let mut count = rates.len() as u32;
            let ext = ash::khr::fragment_shading_rate::Instance::new(&self.instance.entry, &self.instance.raw);
            let result = unsafe { (ext.fp().get_physical_device_fragment_shading_rates_khr)(
                self.raw, &mut count, rates.as_mut_ptr()) };
            let mut properties = vk::PhysicalDeviceFragmentShadingRatePropertiesKHR::default();
            unsafe { self.instance.raw.get_physical_device_properties2(self.raw,
                &mut vk::PhysicalDeviceProperties2::default().push_next(&mut properties)) };
            let min = properties.min_fragment_shading_rate_attachment_texel_size;
            let max = properties.max_fragment_shading_rate_attachment_texel_size;
            let formats = unsafe { self.instance.raw.get_physical_device_format_properties(self.raw, vk::Format::R8_UINT) };
            if min.width <= 8 && min.height <= 8 && max.width >= 8 && max.height >= 8
                && formats.optimal_tiling_features.contains(vk::FormatFeatureFlags::FRAGMENT_SHADING_RATE_ATTACHMENT_KHR)
                && vrs.attachment_fragment_shading_rate == vk::TRUE
                && vrs.pipeline_fragment_shading_rate == vk::TRUE && result == vk::Result::SUCCESS
                && [(1,2), (2,1), (2,2)].iter().all(|&(w,h)| rates[..count as usize].iter().any(|r|
                    r.fragment_size.width == w && r.fragment_size.height == h &&
                    r.sample_counts.contains(vk::SampleCountFlags::TYPE_1)))
            {
                enabled_extensions.push(vrs_name);
            }
        }
        let mut vrs_request = vk::PhysicalDeviceFragmentShadingRateFeaturesKHR::default()
            .pipeline_fragment_shading_rate(true).attachment_fragment_shading_rate(true);
