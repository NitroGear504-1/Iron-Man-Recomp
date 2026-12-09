// The tiled_offset helper below is an HLSL adaptation of the ReXGlue/Xenia
// SDK helper GetTiledOffset2D (src/xenos/texture_layout.cpp), BSD-3-Clause.
// See THIRD-PARTY-NOTICES.md for the applicable upstream notice,
// the credited components and the modification description.
#pragma once
// GPU texture untile and format conversion.
// Addressing matches rex::xenos::GetTiledOffset2D (BSD-3-Clause SDK source);
// that helper is the confirmed SDK adaptation and is retained unchanged. The
// byte-order mapping and the format conversions below were written from the
// documented Xenos endian modes and channel layouts.
inline constexpr const char *kNativeUntileCS = R"hlsl(
cbuffer P:register(b0){uint nx,ny,pitch_bytes,block_log2;uint endian_mode,tiled,ox,oy;
 uint layer_base,dest_base,dest_pitch,guest_format;uint width,height,source_size,pad;};
ByteAddressBuffer source:register(t0);RWByteAddressBuffer dest:register(u0);
// Confirmed BSD-3-Clause SDK adaptation of rex::xenos::GetTiledOffset2D.
uint tiled_offset(uint x,uint y){
 uint pitch=((pitch_bytes>>block_log2)+31)&~31;
 uint macro=((x>>5)+(y>>5)*(pitch>>5))<<(block_log2+7);
 uint micro=((x&7)+((y&14)<<2))<<block_log2;
 uint offset=macro+((micro&~15)<<1)+(micro&15)+((y&1)<<4);
 return ((offset&~511)<<3)+((y&16)<<7)+((offset&448)<<2)+
        (((((y&8)>>2)+(x>>3))&3)<<6)+(offset&63);
}
// Xenos endian modes name the byte lane that carries each byte of a guest
// value inside a 32-bit word: none, 8-in-16, 8-in-32 and 16-in-32. The mask
// is the lane difference the mode applies.
uint byte_mask(){
  if(endian_mode==1)return 1;
  if(endian_mode==2)return 3;
  if(endian_mode==3)return 2;
  return 0;
}
// Source byte lane that lands on destination byte lane 'index'.
uint lane_map(uint index){return index^byte_mask();}
// Byte-order mapping for one 32-bit word.
uint reorder(uint word){
  uint result=0;
  [unroll]for(uint index=0;index<4;++index)
    result|=((word>>(lane_map(index)*8))&255)<<(index*8);
  return result;
}
// Guest byte address of the texel or block at (x,y) of the current layer.
uint source_address(uint x,uint y){
  uint bpb=1u<<block_log2;
  return layer_base+(tiled?tiled_offset(x+ox,y+oy):
                     (y+oy)*pitch_bytes+(x+ox)*bpb);
}
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
  if(id.x>=nx||id.y>=ny)return;
  uint bpb=1u<<block_log2;
  if(bpb==1){
    // One byte per texel: a thread owns four texels and writes them as one
    // 32-bit word. Texels past the row end stay zero.
    if(id.x*4>=nx)return;
    uint value=0;
    for(uint slot=0;slot<4;++slot){
      uint x=id.x*4+slot;
      if(x<nx){
        uint address=source_address(x,id.y)^byte_mask();
        if(address<source_size)
          value|=((source.Load(address&~3)>>((address&3)*8))&255)<<(slot*8);
      }
    }
    dest.Store(dest_base+id.y*dest_pitch+id.x*4,value);
    return;
  }
  // One block per thread. The expanded formats write four bytes per texel,
  // the remaining formats copy the block unchanged.
  uint address=source_address(id.x,id.y);
  bool expanded=guest_format==3||guest_format==15;
  uint output=dest_base+id.y*dest_pitch+id.x*(expanded?4:bpb);
  if(address+bpb>source_size){dest.Store(output,0);return;}
  if(guest_format==58){
    // DXT3A: eight alpha bytes per 4x4 block holding sixteen 4-bit values in
    // row-major order. The block is stored as two 32-bit words.
    uint base=address&3;
    uint first=reorder(source.Load(address&~3));
    uint second=reorder(source.Load((address&~3)+4));
    uint block0=base?((first>>(base*8))|(second<<(32-base*8))):first;
    uint block1=base?((second>>(base*8))|
                     (reorder(source.Load((address&~3)+8))<<(32-base*8))):second;
    for(uint row=0;row<4;++row)if(id.y*4+row<height){
      uint nibbles=(row<2?block0:block1)>>((row&1)*16),value=0;
      for(uint c=0;c<4;c++)value|=(((nibbles>>(c*4))&15)*17)<<(c*8);
      dest.Store(dest_base+(id.y*4+row)*dest_pitch+id.x*4,value);
    }
    return;
  }
  if(expanded){
    // 1_5_5_5 and 4_4_4_4: one 16-bit value per texel, expanded to RGBA8.
    uint value=(reorder(source.Load(address&~3))>>((address&3)*8))&65535;
    uint rgba=0;
    if(guest_format==15){
      // Four 4-bit channels, each scaled by 17 to eight bits.
      for(uint c=0;c<4;c++)rgba|=(((value>>(c*4))&15)*17)<<(c*8);
    }else{
      // Three 5-bit channels scaled to eight bits by replicating the low
      // bits, and a single alpha bit.
      for(uint c=0;c<3;c++){uint n=(value>>(c*5))&31;rgba|=((n<<3)|(n>>2))<<(c*8);}
      rgba|=(value&32768)?0xff000000:0;
    }
    dest.Store(output,rgba);
    return;
  }
  // The remaining formats copy the block, applying the byte-order mapping.
  for(uint b=0;b<bpb;b+=4)dest.Store(output+b,reorder(source.Load(address+b)));
}
)hlsl";
