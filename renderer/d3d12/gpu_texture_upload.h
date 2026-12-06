#pragma once
// Addressing matches rex::xenos::GetTiledOffset2D (BSD-3-Clause SDK source).
// One thread copies one native compressed block or one uncompressed texel.
inline constexpr const char *kNativeUntileCS = R"hlsl(
cbuffer P:register(b0){uint nx,ny,pitch_bytes,block_log2;uint endian_mode,tiled,ox,oy;
 uint layer_base,dest_base,dest_pitch,guest_format;uint width,height,source_size,pad;};
ByteAddressBuffer source:register(t0);RWByteAddressBuffer dest:register(u0);
uint tiled_offset(uint x,uint y){
 uint pitch=((pitch_bytes>>block_log2)+31)&~31;
 uint macro=((x>>5)+(y>>5)*(pitch>>5))<<(block_log2+7);
 uint micro=((x&7)+((y&14)<<2))<<block_log2;
 uint offset=macro+((micro&~15)<<1)+(micro&15)+((y&1)<<4);
 return ((offset&~511)<<3)+((y&16)<<7)+((offset&448)<<2)+
        (((((y&8)>>2)+(x>>3))&3)<<6)+(offset&63);
}
uint swapped(uint v){
 if(endian_mode==1)return ((v<<8)&0xff00ff00)|((v>>8)&0x00ff00ff);
 if(endian_mode==2)return ((v&255)<<24)|((v&65280)<<8)|((v>>8)&65280)|(v>>24);
 if(endian_mode==3)return (v<<16)|(v>>16);return v;
}
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
 if(id.x>=nx||id.y>=ny)return;
 uint bpb=1u<<block_log2;
 if(bpb==1){
   if(id.x*4>=nx)return;uint value=0;
   for(uint lane=0;lane<4;lane++)if(id.x*4+lane<nx){
     uint x=id.x*4+lane;
     uint address=layer_base+(tiled?tiled_offset(x+ox,id.y+oy):(id.y+oy)*pitch_bytes+x+ox);
     address^=endian_mode==1?1:endian_mode==2?3:endian_mode==3?2:0;
     if(address<source_size)value|=((source.Load(address&~3)>>((address&3)*8))&255)<<(lane*8);
   }
   dest.Store(dest_base+id.y*dest_pitch+id.x*4,value);return;
 }
 uint address=layer_base+(tiled?tiled_offset(id.x+ox,id.y+oy):
                          (id.y+oy)*pitch_bytes+((id.x+ox)<<block_log2));
 bool expanded=guest_format==3||guest_format==15;
 uint output=dest_base+id.y*dest_pitch+id.x*(expanded?4:bpb);
 if(address+bpb>source_size){dest.Store(output,0);return;}
 if(guest_format==58){
   uint low=swapped(source.Load(address)),high=swapped(source.Load(address+4));
   for(uint row=0;row<4;row++)if(id.y*4+row<height){
     uint nibbles=((row<2)?low:high)>>((row&1)*16),value=0;
     for(uint c=0;c<4;c++)value|=(((nibbles>>(c*4))&15)*17)<<(c*8);
     dest.Store(dest_base+(id.y*4+row)*dest_pitch+id.x*4,value);
   }
   return;
 }
 if(expanded){
   uint v=(swapped(source.Load(address&~3))>>((address&3)*8))&65535;
   uint rgba=0;
   if(guest_format==15){for(uint c=0;c<4;c++)rgba|=(((v>>(c*4))&15)*17)<<(c*8);}
   else {for(uint c=0;c<3;c++){uint n=(v>>(c*5))&31;rgba|=((n<<3)|(n>>2))<<(c*8);}
         rgba|=(v&32768)?0xff000000:0;}
   dest.Store(output,rgba);
 }else {for(uint b=0;b<bpb;b+=4)dest.Store(output+b,swapped(source.Load(address+b)));}
}
)hlsl";
