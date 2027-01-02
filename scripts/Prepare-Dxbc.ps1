# SPDX-License-Identifier: GPL-3.0-only
# Prepare title-private ReXGlue shader translators in memory. The SDK is read only.
param([Parameter(Mandatory)][string]$SdkSource)
$ErrorActionPreference = 'Stop'
$folder = Join-Path $SdkSource 'src/gpu/xenos/pipeline/shader'

function Edit-DxbcSite([string]$Source, [string]$Site, [string]$Before, [string]$After) {
    $beforeLF = $Before.ReplaceLineEndings("`n")
    $at = $Source.IndexOf($beforeLF, [StringComparison]::Ordinal)
    if ($at -lt 0 -or $at -ne $Source.LastIndexOf($beforeLF, [StringComparison]::Ordinal)) {
        throw "Expected one DXBC site for $Site. Review the SDK source."
    }
    return $Source.Replace($beforeLF, $After.ReplaceLineEndings("`n"))
}

$main = [IO.File]::ReadAllText((Join-Path $folder 'dxbc_translator.cpp')).ReplaceLineEndings("`n")
$fetch = [IO.File]::ReadAllText((Join-Path $folder 'dxbc_translator_fetch.cpp')).ReplaceLineEndings("`n")
$om = [IO.File]::ReadAllText((Join-Path $folder 'dxbc_translator_om.cpp')).ReplaceLineEndings("`n")

$before = @'
    a_.OpRoundNI(dxbc::Dest::R(param_gen_temp, 0b0011), dxbc::Src::V1D(in_reg_ps_position_));
'@
$after = @'
    if (GetDXBCShaderModification().value & (uint64_t(1) << 63)) {
      a_.OpMul(dxbc::Dest::R(param_gen_temp, 0b0011), dxbc::Src::V1D(in_reg_ps_position_),
               dxbc::Src::LF(0.5f));
      a_.OpRoundNI(dxbc::Dest::R(param_gen_temp, 0b0011), dxbc::Src::R(param_gen_temp));
    } else {
      a_.OpRoundNI(dxbc::Dest::R(param_gen_temp, 0b0011), dxbc::Src::V1D(in_reg_ps_position_));
    }
'@
$main = Edit-DxbcSite $main 'particle position' $before $after

$before = @'
      a_.OpMul(dxbc::Dest::R(param_gen_temp, resolution_scaled_axes), dxbc::Src::R(param_gen_temp),
               dxbc::Src::LF(1.0f / static_cast<f32>(draw_resolution_scale_x_),
                             1.0f / static_cast<f32>(draw_resolution_scale_y_), 1.0f, 1.0f));
'@
$after = @'
      a_.OpMul(dxbc::Dest::R(param_gen_temp, resolution_scaled_axes), dxbc::Src::R(param_gen_temp),
               LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + 48, dxbc::Src::kXYZW));
'@
$main = Edit-DxbcSite $main 'pixel position scale' $before $after

$before = @'
          a_.OpAdd(
              dxbc::Dest::R(coord_and_sampler_temp, normalized_components_with_scaled_offsets),
              coord_operand,
              dxbc::Src::LF(offsets[0] / static_cast<f32>(draw_resolution_scale_x_),
                            offsets[1] / static_cast<f32>(draw_resolution_scale_y_), 0.0f, 0.0f));
'@
$after = @'
          a_.OpMAd(
              dxbc::Dest::R(coord_and_sampler_temp, normalized_components_with_scaled_offsets),
              offsets_src,
              LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + 0, dxbc::Src::kXYZW),
              coord_operand);
'@
$fetch = Edit-DxbcSite $fetch 'unnormalized offset' $before $after

$before = @'
          a_.OpMAd(dxbc::Dest::R(coord_and_sampler_temp, normalized_components_with_scaled_offsets),
                   dxbc::Src::R(coord_and_sampler_temp),
                   dxbc::Src::LF(1.0f / static_cast<f32>(draw_resolution_scale_x_),
                                 1.0f / static_cast<f32>(draw_resolution_scale_y_), 1.0f, 1.0f),
                   coord_operand);
'@
$after = @'
          a_.OpMAd(dxbc::Dest::R(coord_and_sampler_temp, normalized_components_with_scaled_offsets),
                   dxbc::Src::R(coord_and_sampler_temp),
                   LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + 0, dxbc::Src::kXYZW),
                   coord_operand);
'@
$fetch = Edit-DxbcSite $fetch 'normalized offset' $before $after

$before = @'
      a_.OpMovC(scale_dest, scale_src,
                dxbc::Src::LF(static_cast<f32>(draw_resolution_scale_x_),
                              static_cast<f32>(draw_resolution_scale_y_), 1.0f, 1.0f),
                dxbc::Src::LF(1.0f));
'@
$after = @'
      a_.OpMovC(scale_dest, scale_src,
                LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + 16, dxbc::Src::kXYZW),
                dxbc::Src::LF(1.0f));
'@
$fetch = Edit-DxbcSite $fetch 'weight coordinate' $before $after

# With Upscaling Quality > Auto an image of the scene is only in a part of its texture, from the
# left and the top. SetParts in native_d3d12.cpp has the size of each such texture in constants
# that are otherwise only for rasterizer ordered views, and how much of it there is.
$before = @'
      ClampTextureCoordinatesToBorder(instr, coord_and_sampler_temp, size_and_is_3d_temp);

      // Whether the depth filter
'@
$after = @'
      ClampTextureCoordinatesToBorder(instr, coord_and_sampler_temp, size_and_is_3d_temp);

      if (instr.dimension == xenos::FetchOpDimension::k2D) {
        const u32 part_temp = PushSystemTemp();
        const size_t texture_size_offset =
            tfetch_index < 20
                ? offsetof(SystemConstants, edram_poly_offset_front) + tfetch_index * sizeof(u32)
                : offsetof(SystemConstants, edram_rt_keep_mask) +
                      (tfetch_index - 20) * sizeof(u32);
        const dxbc::Src texture_size_src(
            LoadSystemConstant(tfetch_index < 20 ? SystemConstants::Index::kEDRAMStencil
                                                 : SystemConstants::Index::kEDRAMRTKeepMask,
                               texture_size_offset, dxbc::Src::kXXXX));
        const dxbc::Src part_src(LoadSystemConstant(
            SystemConstants::Index::kEDRAMBlendConstant,
            offsetof(SystemConstants, edram_blend_constant), dxbc::Src::kXYZW));
        const dxbc::Dest part_dest(dxbc::Dest::R(part_temp, 0b0011));
        const dxbc::Dest coord_dest(dxbc::Dest::R(coord_and_sampler_temp, 0b0011));
        a_.OpIf(true, texture_size_src);
        // Up to the middle of the last texel, so that none beside it are read.
        a_.OpUBFE(part_dest, dxbc::Src::LU(16), dxbc::Src::LU(0, 16, 0, 0), texture_size_src);
        a_.OpUToF(part_dest, dxbc::Src::R(part_temp));
        a_.OpDiv(part_dest, dxbc::Src::LF(-0.5f), dxbc::Src::R(part_temp));
        a_.OpAdd(part_dest, part_src, dxbc::Src::R(part_temp));
        a_.OpMul(coord_dest, dxbc::Src::R(coord_and_sampler_temp), part_src);
        a_.OpMin(coord_dest, dxbc::Src::R(coord_and_sampler_temp), dxbc::Src::R(part_temp));
        a_.OpEndIf();
        PopSystemTemp();
      }

      // Whether the depth filter
'@
$fetch = Edit-DxbcSite $fetch 'part of a texture' $before $after

$before = @'
void DXBCShaderTranslator::LoadTextureWeights(const ParsedTextureFetchInstruction& instr, u32 axes,
'@
$after = @'
// Same half-down rounding and one-pixel minimum as HostWide and HostHigh.
// For even B, floor((2 * n * host + B - 1) / (2 * B)) = (n * host + B/2 - 1) / B.
static void IronManScaleExtent(dxbc::Assembler& a, u32 temp, u32 axes, dxbc::Src host_pixels) {
  const auto dest = dxbc::Dest::R(temp, axes);
  const auto src = dxbc::Src::R(temp);
  a.OpUMAd(dest, src, host_pixels, dxbc::Src::LU(639, 359, 0, 0));
  a.OpUDiv(dest, dxbc::Dest::Null(), src, dxbc::Src::LU(1280, 720, 1, 1));
  a.OpUMax(dest, src, dxbc::Src::LU(1));
}

void DXBCShaderTranslator::LoadTextureWeights(const ParsedTextureFetchInstruction& instr, u32 axes,
'@
$fetch = Edit-DxbcSite $fetch 'texture extent helper' $before $after

$before = @'
    a_.OpUMul(dxbc::Dest::Null(), dxbc::Dest::R(size_temp, scaled_axes), size_src,
              dxbc::Src::LU(draw_resolution_scale_x_, draw_resolution_scale_y_, 1, 1));
'@
$after = @'
    IronManScaleExtent(a_, size_temp, scaled_axes,
        LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + 32, dxbc::Src::kXYZW));
'@
$fetch = Edit-DxbcSite $fetch 'integer weight extent' $before $after

$before = @'
    a_.OpMul(dxbc::Dest::R(size_host_temp, 0b0011), size_host_src,
             dxbc::Src::LF(static_cast<f32>(draw_resolution_scale_x_),
                           static_cast<f32>(draw_resolution_scale_y_), 1.0f, 1.0f));
'@
$after = @'
    // Snap takes float dimensions. Only X and Y refer to the scaled resolve.
    const auto extent_xy = dxbc::Dest::R(size_host_temp, 0b0011);
    a_.OpFToU(extent_xy, size_host_src);
    IronManScaleExtent(a_, size_host_temp, 0b0011,
        LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + 32, dxbc::Src::kXYZW));
    a_.OpUToF(extent_xy, size_host_src);
'@
$fetch = Edit-DxbcSite $fetch 'snapped texel extent' $before $after

$before = @'
  a_.OpFToU(dxbc::Dest::R(temp, 0b0011), dxbc::Src::V1D(in_reg_ps_position_));
  // Every host pixel of a guest pixel takes that guest pixel's offset.
  if (draw_resolution_scale_x_ > 1 || draw_resolution_scale_y_ > 1) {
    a_.OpUDiv(dxbc::Dest::R(temp, 0b0011), dxbc::Dest::Null(), dxbc::Src::R(temp),
              dxbc::Src::LU(draw_resolution_scale_x_, draw_resolution_scale_y_, 1, 1));
  }
'@
$after = @'
  // Select the dither offset at the guest pixel containing this host pixel center.
  const auto host_xy = dxbc::Dest::R(temp, 0b0011);
  a_.OpMul(host_xy, dxbc::Src::V1D(in_reg_ps_position_),
           LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + 48, dxbc::Src::kXYZW));
  a_.OpFToU(host_xy, dxbc::Src::R(temp));
'@
$om = Edit-DxbcSite $om 'alpha-to-coverage pixel' $before $after

# With HDR the picture of the scene has 16 bits with an exponent. What is brighter than white stays
# there, but alpha still has to end at 1, as it does in 8 bits: it says how much of a draw covers
# what is behind it, and how much glows. PrepareSmoothing in native_d3d12.cpp sets the flag.
$before = @'
    a_.OpMov(dxbc::Dest::O(i), dxbc::Src::R(system_temp_color));
  }
  PopSystemTemp();
'@
$after = @'
    if (i == 0) {
      a_.OpAnd(dxbc::Dest::R(gamma_temp, 0b0001), LoadFlagsSystemConstant(),
               dxbc::Src::LU(uint32_t(1) << 31));
      a_.OpIf(true, dxbc::Src::R(gamma_temp, dxbc::Src::kXXXX));
      a_.OpMax(dxbc::Dest::R(system_temp_color), dxbc::Src::R(system_temp_color),
               dxbc::Src::LF(0.0f));
      a_.OpMin(dxbc::Dest::R(system_temp_color), dxbc::Src::R(system_temp_color),
               dxbc::Src::LF(4.0f, 4.0f, 4.0f, 1.0f));
      a_.OpEndIf();
    }
    a_.OpMov(dxbc::Dest::O(i), dxbc::Src::R(system_temp_color));
  }
  PopSystemTemp();
'@
$om = Edit-DxbcSite $om 'light above white' $before $after

$before = @'
    a_.OpMov(dxbc::Dest::OMask(), coverage_src);
'@
$after = @'
    // The title knows no more than four samples. With MSAA 8x the others follow these.
    const dxbc::Src coverage_all(dxbc::Src::R(coverage_temp).Select(coverage_temp_component));
    a_.OpIShL(dxbc::Dest::R(temp, 0b1000), coverage_all, dxbc::Src::LU(4));
    a_.OpOr(dxbc::Dest::OMask(), coverage_all, dxbc::Src::R(temp, dxbc::Src::kWWWW));
'@
$om = Edit-DxbcSite $om 'alpha-to-coverage samples' $before $after

if ($fetch -match 'static_cast<f32>\(draw_resolution_scale_|Src::LU\(draw_resolution_scale_') {
    throw 'Unconverted DXBC texture scale. Review the SDK source.'
}
return @{
    'native_dxbc_translator.cpp' = $main
    'native_dxbc_translator_fetch.cpp' = $fetch
    'native_dxbc_translator_om.cpp' = $om
}
