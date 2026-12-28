param([Parameter(Mandatory)][string]$SdkSource, [string]$GameRoot, [string]$WorkRoot)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Local-Environment.ps1" -IgnoreLocalSettings:([bool]$WorkRoot)
$taskRoot=$workspace
if (!$WorkRoot) { $WorkRoot = $workspace }
$SdkSource = (Resolve-Path -LiteralPath $SdkSource).Path
Assert-PinnedSdk $SdkSource
$GameRoot = Get-LocalPath GameRoot $GameRoot 'extracted_game'
$guestOutput = Join-Path $WorkRoot 'generated/default'
Assert-GuestOutputIdentity $guestOutput $GameRoot $SdkSource
. "$PSScriptRoot/Guest-Selectors.ps1"
# Unit numbering is a codegen partitioning detail, not an ABI. Discover
# each required routine uniquely, then use the aggregate declaration header.
$taskUnits = @{}
foreach ($unit in Get-ChildItem $guestOutput -Filter 'IronMan_recomp.*.cpp') {
  $text = [IO.File]::ReadAllText($unit.FullName)
  foreach ($match in [regex]::Matches($text,'(?m)^DEFINE_REX_FUNC\((sub_[0-9A-Fa-f]+)\) \{')) {
    $symbol = $match.Groups[1].Value
    if ($taskUnits.ContainsKey($symbol)) { throw "Duplicate generated routine: $symbol" }
    $taskUnits[$symbol] = $unit.FullName
  }
}
function Read-GeneratedUnit([string]$symbol) {
  if (!$taskUnits.ContainsKey($symbol)) { throw "Missing generated routine: $symbol" }
  Get-Content -LiteralPath $taskUnits[$symbol] -Raw
}
# Validate all three sites before writing any wrapper outputs.
$taskLoader = Convert-GuestLoader (Read-GeneratedUnit sub_8210AF40)
$taskStrings = Convert-GuestStrings (Read-GeneratedUnit sub_8210A2F8)
$taskGpuWait = Convert-GuestGpuWait (Read-GeneratedUnit sub_823206D8)
$taskBuild=Join-Path $WorkRoot 'out/native-release'
New-Item -ItemType Directory -Force $taskBuild | Out-Null
$taskGeneratedBefore=@{}
foreach($taskFile in Get-ChildItem -LiteralPath $taskBuild -Filter '*.cpp' -File){
 $taskGeneratedBefore[$taskFile.FullName]=@{Hash=(Get-FileHash -LiteralPath $taskFile.FullName).Hash;Time=$taskFile.LastWriteTimeUtc}
}
$taskHooks=Get-Content (Join-Path $taskRoot 'src/IronMan_hooks.cpp') -Raw
$taskHooks='#include "bridge.h"'+"`n"+'#include "tick_clock.h"'+"`n"+$taskHooks
$taskHooks='#include "guest_probe.h"'+"`n"+$taskHooks
$taskHooks='#include "simulation_trace.h"'+"`n"+$taskHooks
$taskHooks=$taskHooks.Replace('extern "C" REX_FUNC(__imp__sub_822EDB20);','extern "C" REX_FUNC(__imp__sub_822EDB20);'+"`n"+'extern "C" REX_FUNC(IronManProfiledUpdate);')
$taskHooks=$taskHooks.Replace('__imp__sub_822EDB20(ctx, base);','if(ironman_probe::Enabled() || IronManManualTelemetryActive()) IronManProfiledUpdate(ctx,base); else __imp__sub_822EDB20(ctx, base);')
if(!$taskHooks.Contains('ironman_tick::Step(elapsed, first)')){throw 'Frame step anchor changed'}
$taskHooks=$taskHooks.Replace('StoreGuestFloat(base, kFrameDelta, delta);','ironman_tick::Publish(base,delta);')
$taskHooks=$taskHooks.Replace('if (first) state.report = now;', 'if (first) { state.report = now; REXGPU_INFO("IRONMAN_SIMULATION realtime=true split_physics={}",ironman_tick::SafeSimulation()); }')
# The integration hook is not called during the cinematic. Don't attribute the
# whole inactive interval to the first resumed Havok step's real-time rate.
$taskHooks=$taskHooks.Replace('const double wall = std::chrono::duration<double>(now - last).count();',@"
static thread_local auto last_call=now;
const double gap=std::chrono::duration<double>(now-last_call).count();
last_call=now;
if(gap>0.25) {
  REXGPU_INFO("IRONMAN_PHYSICS_INACTIVE_GAP seconds={:.6f}",gap);
  last=now;consumed=0;steps=0;return;
}
const double wall = std::chrono::duration<double>(now - last).count();
"@)
$taskHooks=$taskHooks.Replace('REX_HOOK_RAW(sub_82321210) {',@'
REX_HOOK_RAW(sub_82321210) {
  const uint32_t args[]={ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32,ctx.r10.u32};
  IronManHook(0x82321210,args,uint32_t(ctx.lr),nullptr,0);
'@)
$taskHooks=$taskHooks.Replace('REX_HOOK_RAW(sub_822EDB20) {','REX_HOOK_RAW(sub_822EDB20) { IronManGuestScope timing(0x822EDB20);')
$taskHooks=$taskHooks.Replace('REX_HOOK_RAW(sub_82551218) {','REX_HOOK_RAW(sub_82551218) { IronManGuestScope timing(0x82551218);')
$taskHooks=$taskHooks.Replace('IronManGuestScope timing(0x82551218);','IronManGuestScope timing(0x82551218); ironman_tick::Check(base,0x82551218);')
[IO.File]::WriteAllText((Join-Path $taskBuild 'playable_hooks.cpp'),$taskHooks)
$taskText=[Text.StringBuilder]::new()
[void]$taskText.AppendLine('#include "bridge.h"')
[void]$taskText.AppendLine('#include "tick_clock.h"')
[void]$taskText.AppendLine('#include "simulation_trace.h"')
[void]$taskText.AppendLine('#include <rex/ppc/hook.h>')
[void]$taskText.AppendLine('extern "C" REX_FUNC(IronManObserveActorStateTransition);')
[void]$taskText.AppendLine('extern "C" REX_FUNC(IronManPacedLoading);')
foreach($taskHook in (Get-Content (Join-Path $taskRoot 'config/hook_catalog.json') -Raw|ConvertFrom-Json).hooks){
    if($taskHook.symbol -eq 'sub_82321210'){continue}
    $taskPayload=if($taskHook.symbol -in 'sub_82327460','sub_82327540'){'(ctx.r5.u32 && ctx.r6.u32 <= 256) ? base + ctx.r5.u32 : nullptr'}else{'nullptr'}
    $taskBytes=if($taskHook.symbol -in 'sub_82327460','sub_82327540'){'ctx.r6.u32 <= 256 ? ctx.r6.u32*16 : 0'}else{'0'}
    $taskTiming=if($taskHook.symbol -in 'sub_822EE610','sub_82326948','sub_82320318'){"IronManGuestScope timing($($taskHook.address));"}else{''}
    [void]$taskText.AppendLine(@"
extern "C" REX_FUNC(__imp__$($taskHook.symbol));
REX_HOOK_RAW($($taskHook.symbol)) {
 $taskTiming
 const uint32_t args[]={ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32,ctx.r10.u32};
 IronManHook($($taskHook.address),args,uint32_t(ctx.lr),$taskPayload,$taskBytes);
 __imp__$($taskHook.symbol)(ctx,base);
}
"@)
}
$taskExisting=@((Get-Content (Join-Path $taskRoot 'config/hook_catalog.json') -Raw|ConvertFrom-Json).hooks.symbol)
foreach($taskConsumer in @('sub_8223DE60','sub_822944C8','sub_822F0660','sub_8224E3D0','sub_822160B0','sub_822192B8','sub_821FDE80','sub_822DEC30','sub_822BD9A8','sub_8224AE18','sub_82209D88','sub_8224D680','sub_822ADD98','sub_8210AF40','sub_8229B1D0','sub_822A8FB8','sub_822C1D68')){
 if($taskConsumer -in $taskExisting){continue}
 $taskPC=$taskConsumer.Replace('sub_','0x')
 $taskObserve=if($taskConsumer -in 'sub_822160B0','sub_822192B8'){'const uint32_t entity=ctx.r3.u32;'}else{''}
 $taskAfter=if($taskObserve){"ironman_sim::Entity(base,entity,$taskPC);"}else{''}
 [void]$taskText.AppendLine("extern `"C`" REX_FUNC(__imp__$taskConsumer); REX_HOOK_RAW($taskConsumer) { $taskObserve ironman_tick::Check(base,$taskPC); __imp__$taskConsumer(ctx,base); $taskAfter }")
}
[void]$taskText.Replace('__imp__sub_8210AF40(ctx,base);','IronManPacedLoading(ctx,base);')
# Observe the existing state-setter boundary without replacing its tick check
# or registering a second hook. Generated guest title units stay untouched.
if(!$taskText.ToString().Contains('__imp__sub_822C1D68(ctx,base);')){throw 'State transition observation anchor changed'}
[void]$taskText.Replace('__imp__sub_822C1D68(ctx,base);','IronManObserveActorStateTransition(ctx,base);')
[IO.File]::WriteAllText((Join-Path $taskBuild 'guest_hooks.cpp'),$taskText.ToString())
$taskLoader=[regex]::Replace($taskLoader,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_load::Chunk chunk('+$m.Groups[2].Value+','+$taskCallee+'); '+$m.Groups[4].Value+' }'
})
[IO.File]::WriteAllText((Join-Path $taskBuild 'IronManPacedLoading.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "loading_pacer.h"'+"`n"+'extern "C" REX_FUNC(IronManStringTable); extern "C" REX_FUNC(IronManAssetConstructor);'+"`n"+$taskLoader)
[IO.File]::WriteAllText((Join-Path $taskBuild 'IronManStringTable.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "loading_pacer.h"'+"`n"+$taskStrings)
$taskAsset=[regex]::Match((Read-GeneratedUnit sub_82109200),'(?ms)^DEFINE_REX_FUNC\(sub_82109200\) \{.*?^\}').Value
if(!$taskAsset){throw 'Asset constructor anchor missing'}
$taskAsset=$taskAsset.Replace('DEFINE_REX_FUNC(sub_82109200)','extern "C" REX_FUNC(IronManAssetConstructor)')
$taskAsset=[regex]::Replace($taskAsset,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_load::Chunk chunk('+$m.Groups[2].Value+','+$taskCallee+'); '+$m.Groups[4].Value+' }'
})
[IO.File]::WriteAllText((Join-Path $taskBuild 'IronManAssetConstructor.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "loading_pacer.h"'+"`n"+$taskAsset)
[IO.File]::WriteAllText((Join-Path $taskBuild 'IronManPacedGpuWait.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "gpu_wait.h"'+"`n"+$taskGpuWait)
# Keep the generated title units untouched. This optional copy measures each
# direct/virtual call in the main update; normal play uses its original body.
$taskUpdateSource=Read-GeneratedUnit sub_822EDB20
$taskUpdate=[regex]::Match($taskUpdateSource,'(?ms)^DEFINE_REX_FUNC\(sub_822EDB20\) \{.*?^\}').Value
if(!$taskUpdate){throw 'Main update profiling anchor changed'}
$taskUpdate=$taskUpdate.Replace('DEFINE_REX_FUNC(sub_822EDB20)','extern "C" REX_FUNC(IronManProfiledUpdate)')
$taskUpdate=[regex]::Replace($taskUpdate,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_probe::Call call('+$m.Groups[2].Value+','+$taskCallee+',ctx.r3.u32); '+$m.Groups[4].Value+' }'
})
$taskUpdate=$taskUpdate.Replace('sub_822EE118(ctx, base);','IronManProfiledSceneUpdate(ctx, base);')
[IO.File]::WriteAllText((Join-Path $taskBuild 'profiled_update.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "guest_probe.h"'+"`n"+'extern "C" REX_FUNC(IronManProfiledSceneUpdate);'+"`n"+$taskUpdate)
$taskSceneSource=Read-GeneratedUnit sub_822EE118
$taskScene=[regex]::Match($taskSceneSource,'(?ms)^DEFINE_REX_FUNC\(sub_822EE118\) \{.*?^\}').Value
if(!$taskScene){throw 'Scene update profiling anchor changed'}
$taskScene=$taskScene.Replace('DEFINE_REX_FUNC(sub_822EE118)','extern "C" REX_FUNC(IronManProfiledSceneUpdate)')
$taskScene=[regex]::Replace($taskScene,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_probe::Call call('+$m.Groups[2].Value+','+$taskCallee+',ctx.r3.u32); '+$m.Groups[4].Value+' }'
})
[IO.File]::WriteAllText((Join-Path $taskBuild 'profiled_scene_update.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "guest_probe.h"'+"`n"+$taskScene)
# Resolve the scene's virtual object-update target without changing normal
# dispatch. These diagnostic copies expose expensive leaf calls inside it.
$taskProbeSpecs=@(
 @{Symbol='sub_82219058';Unit=26;Name='IronManProfiledEntity'},
 @{Symbol='sub_82217DA8';Unit=87;Name='IronManProfiledObjectWork'},
 @{Symbol='sub_822196A0';Unit=81;Name='IronManProfiledTransforms'},
 @{Symbol='sub_82223130';Unit=76;Name='IronManProfiledComponent'},
 @{Symbol='sub_822244E0';Unit=4;Name='IronManProfiledComponentLeaf'},
 @{Symbol='sub_824B7EA8';Unit=66;Name='IronManProfiledRegistration'},
 @{Symbol='sub_82227A08';Unit=55;Name='IronManProfiledRegistrationEntries'},
 @{Symbol='sub_8253BD90';Unit=85;Name='IronManProfiledWorldBodies'},
 @{Symbol='sub_8253C8B8';Unit=82;Name='IronManProfiledWorldConstraints'},
 @{Symbol='sub_82536158';Unit=24;Name='IronManProfiledWorldBody'},
 @{Symbol='sub_8259B5D0';Unit=95;Name='IronManProfiledBroadphase'},
 @{Symbol='sub_82540830';Unit=87;Name='IronManProfiledMotionUpdate'},
 @{Symbol='sub_82540628';Unit=43;Name='IronManProfiledMovedBody'},
 @{Symbol='sub_8224F0E0';Unit=90;Name='IronManProfiledResourceFactory'},
 @{Symbol='sub_8220E460';Unit=61;Name='IronManProfiledEntityFactory'},
 @{Symbol='sub_82552328';Unit=1;Name='IronManProfiledCollisionRefresh'},
 @{Symbol='sub_8224DB40';Unit=51;Name='IronManProfiledResourceLoad'},
 @{Symbol='sub_8220AFE8';Unit=94;Name='IronManProfiledPhysicsLoad'},
 @{Symbol='sub_822DDF98';Unit=7;Name='IronManProfiledCommandDrain'},
 @{Symbol='sub_822DE1A8';Unit=74;Name='IronManProfiledCommandDispatch'},
 @{Symbol='sub_822EE040';Unit=75;Name='IronManProfiledTimedCallbacks'}
)
$taskProbeForward=($taskProbeSpecs|ForEach-Object {'extern "C" REX_FUNC('+ $_.Name+');'}) -join "`n"
foreach($taskSpec in $taskProbeSpecs){
 $taskProbeOriginal=Read-GeneratedUnit $taskSpec.Symbol
 $taskProbeBody=[regex]::Match($taskProbeOriginal,'(?ms)^DEFINE_REX_FUNC\('+$taskSpec.Symbol+'\) \{.*?^\}').Value
 if(!$taskProbeBody){throw "Profiling anchor missing: $($taskSpec.Symbol)"}
 $taskProbeBody=$taskProbeBody.Replace('DEFINE_REX_FUNC('+$taskSpec.Symbol+')','extern "C" REX_FUNC('+$taskSpec.Name+')')
 $taskProbeBody=[regex]::Replace($taskProbeBody,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
  param($m)
  $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
  $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_probe::Call call('+$m.Groups[2].Value+','+$taskCallee+',ctx.r3.u32); '+$m.Groups[4].Value+' }'
 })
 foreach($taskRedirect in $taskProbeSpecs){$taskProbeBody=$taskProbeBody.Replace($taskRedirect.Symbol+'(ctx, base);',$taskRedirect.Name+'(ctx, base);')}
 [IO.File]::WriteAllText((Join-Path $taskBuild ($taskSpec.Name+'.cpp')),'#include "IronMan_funcs.h"'+"`n"+'#include "guest_probe.h"'+"`n"+$taskProbeForward+"`n"+$taskProbeBody)
}
[IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),@'

extern "C" REX_FUNC(__imp__sub_82219058);
extern "C" REX_FUNC(IronManProfiledEntity);
REX_HOOK_RAW(sub_82219058) {
 const uint32_t entity=ctx.r3.u32;
 if(ironman_probe::Enabled() || IronManManualTelemetryActive()) IronManProfiledEntity(ctx,base);
 else __imp__sub_82219058(ctx,base);
 ironman_sim::Entity(base,entity);
}
'@.Replace('REX_HOOK_RAW(sub_82219058)',"#include `"guest_probe.h`"`nREX_HOOK_RAW(sub_82219058)"))
[IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),@'

extern "C" REX_FUNC(__imp__sub_82536900);
REX_HOOK_RAW(sub_82536900) {
 const uint64_t world=ctx.r3.u64;
 const float delta=float(ctx.f1.f64);
 const int steps=ironman_sim::PhysicsSteps(delta);
 for(int step=0;step<steps;++step) {
  ctx.r3.u64=world;
  ctx.f1.f64=delta/float(steps);
  ironman_sim::WorldTrace trace(base,uint32_t(world),float(ctx.f1.f64));
  __imp__sub_82536900(ctx,base);
  if(ctx.r3.u32) break;
 }
}
'@)
[IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),@'

extern "C" REX_FUNC(__imp__sub_8259B5D0);
extern "C" REX_FUNC(IronManProfiledBroadphase);
REX_HOOK_RAW(sub_8259B5D0) {
 if(ironman_probe::Enabled()) IronManProfiledBroadphase(ctx,base);
 else __imp__sub_8259B5D0(ctx,base);
}
'@)
foreach($taskPhysics in 'sub_825519D8','sub_82553E30'){
 $taskPC=$taskPhysics.Replace('sub_','0x')
 [IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),"`nextern `"C`" REX_FUNC(__imp__$taskPhysics); REX_HOOK_RAW($taskPhysics) { ctx.f1.f64=ironman_sim::PhysicsDelta(float(ctx.f1.f64),$taskPC); __imp__$taskPhysics(ctx,base); }`n")
}
# Routines that count frames where they should count time. Each copy differs from the
# original in the lines named here, see src/runtime/even_frames.h.
$taskEven=@(
 # How gunships and other hovering enemies turn, lean and come up to speed.
 @{Symbol='sub_822C56C8';Loads=@('f20,-21640(r11)=Blend','f27,-21644(r11)=Blend','f12,0(r24)=Blend','f12,-22200(r11)=Blend')},
 @{Symbol='sub_822C7EC8';Loads=@('f13,-16688(r11)=Blend','f12,-21128(r11)=Blend','f12,-21640(r11)=Blend')},
 @{Symbol='sub_822C43C0';Loads=@('f13,17412(r11)=Keep');Hooked=$true},
 # How the hero stops spinning, and how he drifts while he hovers.
 @{Symbol='sub_822BC718';Loads=@('f1,-22200(r9)=Blend');Hooked=$true},
 @{Symbol='sub_822BE280';Loads=@('f27,-2112(r28)=Push','f26,-21536(r11)=Keep')},
 # The enemies' guns.
 @{Symbol='sub_822B74D0';Line='ctx.f0.f64 = f64(f32(std::fma(ctx.f1.f64, ctx.f31.f64, ctx.f31.f64)));';Add='ctx.f0.f64 = f64(f32(ironman_even::Reload(ctx.f0.f64, ironman_even::GuestFloat(base, ctx.r31.u32 + 12), ctx.f21.f64)));'},
 # The timers of the scripts.
 @{Symbol='sub_822EE040';Line='ctx.cr6.Compare(ctx.f1.f64, ctx.f0.f64);';Add='ctx.cr6.Compare(ironman_even::Due(ctx.r31.u32, ctx.f1.f64, ctx.f30.f64, ctx.f0.f64) ? 1.0 : 0.0, 1.0);';Hooked=$true},
 # The clock of the animated materials.
 @{Symbol='sub_82247D90';Line='ctx.f0.f64 = f64(f32(ctx.f13.f64 + ctx.f0.f64));';Add='ctx.f0.f64 = f64(f32(ctx.f13.f64 + ironman_even::Frames(base)));'}
)
$taskEvenText=[Text.StringBuilder]::new()
[void]$taskEvenText.AppendLine('#include "IronMan_funcs.h"')
[void]$taskEvenText.AppendLine('#include "even_frames.h"')
foreach($taskSpec in $taskEven){
 $taskBody=[regex]::Match((Read-GeneratedUnit $taskSpec.Symbol),'(?ms)^DEFINE_REX_FUNC\('+$taskSpec.Symbol+'\) \{.*?^\}').Value
 if(!$taskBody){throw "Frame time anchor missing: $($taskSpec.Symbol)"}
 $taskName='IronManEven_'+$taskSpec.Symbol
 $taskBody=$taskBody.Replace('DEFINE_REX_FUNC('+$taskSpec.Symbol+')','extern "C" REX_FUNC('+$taskName+')')
 foreach($taskLoad in $taskSpec.Loads){
  $taskParts=$taskLoad.Split('=')
  $taskRegister=$taskParts[0].Split(',')[0]
  $taskPattern='(?m)^(\t// lfs '+[regex]::Escape($taskParts[0])+'\r?\n(?:\tctx\.fpscr\.DisableFlushMode\(\);\r?\n)?\ttemp\.u32 = [^\r\n]+\r?\n\tctx\.'+$taskRegister+'\.f64 = )f64\(temp\.f32\);'
  if([regex]::Matches($taskBody,$taskPattern).Count -ne 1){throw "Frame time anchor changed: $($taskSpec.Symbol) $($taskParts[0])"}
  $taskBody=[regex]::Replace($taskBody,$taskPattern,'${1}f64(f32(ironman_even::'+$taskParts[1]+'(base, temp.f32)));')
 }
 if($taskSpec.Line){
  if([regex]::Matches($taskBody,[regex]::Escape($taskSpec.Line)).Count -ne 1){throw "Frame time anchor changed: $($taskSpec.Symbol)"}
  $taskBody=$taskBody.Replace($taskSpec.Line,$taskSpec.Line+' '+$taskSpec.Add)
 }
 [void]$taskEvenText.AppendLine($taskBody)
 # The others have a hook in src that ends in the copy.
 if(!$taskSpec.Hooked){
  [IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),"`nextern `"C`" REX_FUNC($taskName); REX_HOOK_RAW($($taskSpec.Symbol)) { $taskName(ctx,base); }`n")
 }
}
[IO.File]::WriteAllText((Join-Path $taskBuild 'IronManEvenFrames.cpp'),$taskEvenText.ToString())
# Compile a matching, instrumented command processor into this experimental
# frontend. The SDK checkout and installed SDK remain unchanged.
$taskPacket=Get-Content (Join-Path $SdkSource 'src/gpu/xenos/command_processor.cpp') -Raw
$taskPacket=$taskPacket.Replace('#include "gpu/xenos/command_processor.h"','#include "gpu/xenos/command_processor.h"'+"`n"+'#include "bridge.h"')
$taskMarker='bool CommandProcessor::ExecutePacket(memory::RingBuffer* reader) {'
if(!$taskPacket.Contains($taskMarker)){throw 'SDK packet profiling anchor changed'}
$taskPacket=$taskPacket.Replace($taskMarker,$taskMarker+@'

  static thread_local unsigned packet_depth = 0;
  struct PacketScope {
    bool outer = packet_depth++ == 0;
    std::chrono::steady_clock::time_point start;
    PacketScope() { if(outer) start=std::chrono::steady_clock::now(); }
    ~PacketScope() {
      --packet_depth;
      if(outer) IronManCpuMetric(7, std::chrono::duration<double,std::milli>(
          std::chrono::steady_clock::now()-start).count());
    }
  } packet_scope;
'@)
[IO.File]::WriteAllText((Join-Path $taskBuild 'pm4_command_processor.cpp'),$taskPacket)
$taskTranslator=Get-Content (Join-Path $SdkSource 'src/gpu/xenos/pipeline/shader/dxbc_translator.cpp') -Raw
$taskPosition='a_.OpRoundNI(dxbc::Dest::R(param_gen_temp, 0b0011), dxbc::Src::V1D(in_reg_ps_position_));'
if(!$taskTranslator.Contains($taskPosition)){throw 'SDK particle VPOS anchor changed'}
$taskTranslator=$taskTranslator.Replace($taskPosition,@'
if(GetDXBCShaderModification().value & (uint64_t(1)<<63)) {
  a_.OpMul(dxbc::Dest::R(param_gen_temp,0b0011),dxbc::Src::V1D(in_reg_ps_position_),dxbc::Src::LF(0.5f));
  a_.OpRoundNI(dxbc::Dest::R(param_gen_temp,0b0011),dxbc::Src::R(param_gen_temp));
} else {
  a_.OpRoundNI(dxbc::Dest::R(param_gen_temp, 0b0011), dxbc::Src::V1D(in_reg_ps_position_));
}
'@)
# The renderer takes any size and can change it while the game runs. So the shaders do not
# have the factors over 1280x720 in them, but read them, from constants that only the Xenos
# ROV path has a use for: guest pixels for each rendered one, then the other way round.
$taskFetch=Get-Content (Join-Path $SdkSource 'src/gpu/xenos/pipeline/shader/dxbc_translator_fetch.cpp') -Raw
$taskConstant='LoadSystemConstant(SystemConstants::Index::kEDRAMRTClamp, offsetof(SystemConstants, edram_rt_clamp) + {0}, dxbc::Src::kXYZW)'
$taskX='static_cast<f32>\(draw_resolution_scale_x_\)'
$taskY='static_cast<f32>\(draw_resolution_scale_y_\)'
$taskSmaller='dxbc::Src::LF\(1\.0f / '+$taskX+',\s*1\.0f / '+$taskY+', 1\.0f, 1\.0f\)'
$taskLarger='dxbc::Src::LF\('+$taskX+',\s*'+$taskY+', 1\.0f,\s*1\.0f\)'
$taskOffset='a_\.OpAdd\((\s*dxbc::Dest::R\(coord_and_sampler_temp, normalized_components_with_scaled_offsets\),\s*)coord_operand,\s*dxbc::Src::LF\(offsets\[0\] / '+$taskX+',\s*offsets\[1\] / '+$taskY+', 0\.0f, 0\.0f\)\)'
if([regex]::Matches($taskTranslator,$taskSmaller).Count -ne 1 -or [regex]::Matches($taskFetch,$taskSmaller).Count -ne 1 -or
   [regex]::Matches($taskFetch,$taskLarger).Count -ne 1 -or [regex]::Matches($taskFetch,$taskOffset).Count -ne 1){throw 'SDK resolution scale anchor changed'}
$taskTranslator=[regex]::Replace($taskTranslator,$taskSmaller,($taskConstant -f 0))
$taskFetch=[regex]::Replace($taskFetch,$taskOffset,('a_.OpMAd(${1}offsets_src, '+($taskConstant -f 0)+', coord_operand)'))
$taskFetch=[regex]::Replace($taskFetch,$taskSmaller,($taskConstant -f 0))
$taskFetch=[regex]::Replace($taskFetch,$taskLarger,($taskConstant -f 16))
if($taskFetch -match 'static_cast<f32>\(draw_resolution_scale'){throw 'SDK resolution scale anchor changed'}
[IO.File]::WriteAllText((Join-Path $taskBuild 'native_dxbc_translator_fetch.cpp'),$taskFetch)
[IO.File]::WriteAllText((Join-Path $taskBuild 'native_dxbc_translator.cpp'),$taskTranslator)
$taskOm=Get-Content (Join-Path $SdkSource 'src/gpu/xenos/pipeline/shader/dxbc_translator_om.cpp') -Raw
[IO.File]::WriteAllText((Join-Path $taskBuild 'native_dxbc_translator_om.cpp'),$taskOm)
# Avoid recompiling unchanged generated wrappers merely because regeneration
# touched their timestamps. This keeps iterative guest-hook builds focused.
foreach($taskFile in Get-ChildItem -LiteralPath $taskBuild -Filter '*.cpp' -File){
 $taskPrevious=$taskGeneratedBefore[$taskFile.FullName]
 if($taskPrevious -and (Get-FileHash -LiteralPath $taskFile.FullName).Hash -eq $taskPrevious.Hash){$taskFile.LastWriteTimeUtc=$taskPrevious.Time}
}
