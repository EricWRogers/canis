// One rate map per command encoder. The encoder owns its Vulkan resources
// until the queue has completed every command buffer allocated from it.
std::thread_local! {
    pub static CANIS_XR: core::cell::Cell<(bool,bool,[f32;4])> = const { core::cell::Cell::new((false,false,[0.;4])) };
    pub static CANIS_MAPS: core::cell::Cell<u32> = const { core::cell::Cell::new(0) };
}

#[derive(Default)]
struct RateMap {
    image: vk::Image,
    view: vk::ImageView,
    memory: vk::DeviceMemory,
    buffer: vk::Buffer,
    staging: vk::DeviceMemory,
    extent: vk::Extent3D,
    last: Option<[f32; 4]>,
}
impl RateMap {
    unsafe fn free(&mut self, d: &ash::Device) {
        unsafe {
            d.destroy_image_view(self.view, None);
            d.destroy_image(self.image, None);
            d.destroy_buffer(self.buffer, None);
            d.free_memory(self.memory, None);
            d.free_memory(self.staging, None);
        }
        *self = Self::default();
    }

    unsafe fn prepare(
        &mut self,
        gpu: &DeviceShared,
        cmd: vk::CommandBuffer,
        width: u32,
        height: u32,
    ) -> Result<vk::ImageView, crate::DeviceError> {
        let d = &gpu.raw;
        let extent = vk::Extent3D {
            width: width.div_ceil(8),
            height: height.div_ceil(8),
            depth: 1,
        };
        let range = vk::ImageSubresourceRange::default()
            .aspect_mask(vk::ImageAspectFlags::COLOR)
            .level_count(1)
            .layer_count(1);
        let size = (extent.width * extent.height).next_multiple_of(4) as usize;
        let centers = CANIS_XR.get().2;
        unsafe {
            if self.extent != extent {
                self.free(d);
                let props = gpu
                    .instance
                    .raw
                    .get_physical_device_memory_properties(gpu.physical_device);
                let allocate = |req: vk::MemoryRequirements| {
                    let index = (0..props.memory_type_count)
                        .find(|&i| {
                            req.memory_type_bits & (1 << i) != 0
                                && props.memory_types[i as usize]
                                    .property_flags
                                    .contains(vk::MemoryPropertyFlags::DEVICE_LOCAL)
                        })
                        .ok_or(crate::DeviceError::OutOfMemory)?;
                    d.allocate_memory(
                        &vk::MemoryAllocateInfo::default()
                            .allocation_size(req.size)
                            .memory_type_index(index),
                        None,
                    )
                    .map_err(map_host_device_oom_err)
                };
                self.image = d
                    .create_image(
                        &vk::ImageCreateInfo::default()
                            .image_type(vk::ImageType::TYPE_2D)
                            .format(vk::Format::R8_UINT)
                            .extent(extent)
                            .mip_levels(1)
                            .array_layers(1)
                            .samples(vk::SampleCountFlags::TYPE_1)
                            .usage(
                                vk::ImageUsageFlags::TRANSFER_DST
                                    | vk::ImageUsageFlags::FRAGMENT_SHADING_RATE_ATTACHMENT_KHR,
                            ),
                        None,
                    )
                    .map_err(map_host_device_oom_err)?;
                self.memory = allocate(d.get_image_memory_requirements(self.image))?;
                d.bind_image_memory(self.image, self.memory, 0)
                    .map_err(map_host_device_oom_err)?;
                self.view = d
                    .create_image_view(
                        &vk::ImageViewCreateInfo::default()
                            .image(self.image)
                            .view_type(vk::ImageViewType::TYPE_2D)
                            .format(vk::Format::R8_UINT)
                            .subresource_range(range),
                        None,
                    )
                    .map_err(map_host_device_oom_err)?;
                self.buffer = d
                    .create_buffer(
                        &vk::BufferCreateInfo::default().size(size as u64).usage(
                            vk::BufferUsageFlags::TRANSFER_DST | vk::BufferUsageFlags::TRANSFER_SRC,
                        ),
                        None,
                    )
                    .map_err(map_host_device_oom_err)?;
                self.staging = allocate(d.get_buffer_memory_requirements(self.buffer))?;
                d.bind_buffer_memory(self.buffer, self.staging, 0)
                    .map_err(map_host_device_oom_err)?;
                self.extent = extent;
            }
            // Vulkan encodes the log2 fragment width and height in bits 2 and 0.
            // Use the union of the full-quality regions on devices without layered VRS.
            if self.last != Some(centers) {
                let mut data = alloc::vec![0u8;size];
                let bounds = |a: f32, b: f32, n: u32| {
                    (
                        ((a.min(b) - 0.25) * n as f32 / 8.) as u32,
                        (((a.max(b) + 0.25) * n as f32 / 8.) as u32) + 1,
                    )
                };
                let (x0, x1) = bounds(centers[0], centers[2], width);
                let (y0, y1) = bounds(centers[1], centers[3], height);
                if centers[0] >= 0. {
                    for (y, row) in data.chunks_mut(extent.width as usize).enumerate() {
                        let y_rate = u8::from((y as u32) < y0 || y as u32 >= y1);
                        row.fill(y_rate | 4);
                        let end = row.len().min(x1 as usize);
                        if (x0 as usize) < end {
                            row[x0 as usize..end].fill(y_rate);
                        }
                    }
                }
                for (i, chunk) in data.chunks(65536).enumerate() {
                    d.cmd_update_buffer(cmd, self.buffer, (i * 65536) as u64, chunk);
                }
                let dst = vk::ImageLayout::TRANSFER_DST_OPTIMAL;
                let read = vk::ImageLayout::FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
                let transfer = vk::PipelineStageFlags::TRANSFER;
                let barrier = vk::ImageMemoryBarrier::default()
                    .image(self.image)
                    .subresource_range(range)
                    .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
                    .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED);
                d.cmd_pipeline_barrier(
                    cmd,
                    transfer,
                    transfer,
                    vk::DependencyFlags::empty(),
                    &[vk::MemoryBarrier::default()
                        .src_access_mask(vk::AccessFlags::TRANSFER_WRITE)
                        .dst_access_mask(vk::AccessFlags::TRANSFER_READ)],
                    &[],
                    &[barrier
                        .old_layout(vk::ImageLayout::UNDEFINED)
                        .new_layout(dst)
                        .dst_access_mask(vk::AccessFlags::TRANSFER_WRITE)],
                );
                d.cmd_copy_buffer_to_image(
                    cmd,
                    self.buffer,
                    self.image,
                    dst,
                    &[vk::BufferImageCopy::default()
                        .image_extent(extent)
                        .image_subresource(
                            vk::ImageSubresourceLayers::default()
                                .aspect_mask(vk::ImageAspectFlags::COLOR)
                                .layer_count(1),
                        )],
                );
                d.cmd_pipeline_barrier(
                    cmd,
                    transfer,
                    vk::PipelineStageFlags::FRAGMENT_SHADING_RATE_ATTACHMENT_KHR,
                    vk::DependencyFlags::empty(),
                    &[],
                    &[],
                    &[barrier
                        .old_layout(dst)
                        .new_layout(read)
                        .src_access_mask(vk::AccessFlags::TRANSFER_WRITE)
                        .dst_access_mask(
                            vk::AccessFlags::FRAGMENT_SHADING_RATE_ATTACHMENT_READ_KHR,
                        )],
                );
                self.last = Some(centers);
            }
        }
        CANIS_MAPS.set(CANIS_MAPS.get() + 1);
        Ok(self.view)
    }
}

impl DeviceShared {
    fn rate_pass(
        &self,
        attachments: &[vk::AttachmentDescription],
        colors: &[vk::AttachmentReference],
        depth: vk::AttachmentReference,
        mask: u32,
    ) -> Result<vk::RenderPass, crate::DeviceError> {
        let mut descriptions = attachments
            .iter()
            .map(|a| {
                vk::AttachmentDescription2::default()
                    .format(a.format)
                    .samples(a.samples)
                    .load_op(a.load_op)
                    .store_op(a.store_op)
                    .stencil_load_op(a.stencil_load_op)
                    .stencil_store_op(a.stencil_store_op)
                    .initial_layout(a.initial_layout)
                    .final_layout(a.final_layout)
            })
            .collect::<alloc::vec::Vec<_>>();
        let layout = vk::ImageLayout::FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
        let rate = vk::AttachmentReference2::default()
            .attachment(descriptions.len() as u32)
            .layout(layout);
        descriptions.push(
            vk::AttachmentDescription2::default()
                .format(vk::Format::R8_UINT)
                .samples(vk::SampleCountFlags::TYPE_1)
                .load_op(vk::AttachmentLoadOp::LOAD)
                .store_op(vk::AttachmentStoreOp::STORE)
                .initial_layout(layout)
                .final_layout(layout),
        );
        let mut info = vk::FragmentShadingRateAttachmentInfoKHR::default()
            .fragment_shading_rate_attachment(&rate)
            .shading_rate_attachment_texel_size(vk::Extent2D {
                width: 8,
                height: 8,
            });
        let convert = |r: &vk::AttachmentReference| {
            vk::AttachmentReference2::default()
                .attachment(r.attachment)
                .layout(r.layout)
        };
        let colors = colors.iter().map(convert).collect::<alloc::vec::Vec<_>>();
        let depth = convert(&depth);
        let sub = vk::SubpassDescription2::default()
            .pipeline_bind_point(vk::PipelineBindPoint::GRAPHICS)
            .color_attachments(&colors)
            .depth_stencil_attachment(&depth)
            .view_mask(mask)
            .push_next(&mut info);
        unsafe {
            self.raw
                .create_render_pass2(
                    &vk::RenderPassCreateInfo2::default()
                        .attachments(&descriptions)
                        .subpasses(&[sub]),
                    None,
                )
                .map_err(map_host_device_oom_err)
        }
    }
}
