param([Parameter(Mandatory)][string]$SdkSource)
$ErrorActionPreference='Stop'
$taskRoot=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$SdkSource = (Resolve-Path -LiteralPath $SdkSource).Path
$pin = git -C $SdkSource rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $pin -ne 'ab174322e988a4f461b5adf0ae8ded366b7a1af9') { throw 'Incorrect SDK source pin.' }
if (!(Test-Path (Join-Path $taskRoot 'iron_man/generated/default/sources.cmake'))) { throw 'Run Generate-Local.ps1 first.' }
$taskBuild=Join-Path $taskRoot 'native_renderer_recomp/out/stage8-release'
New-Item -ItemType Directory -Force $taskBuild | Out-Null
$taskGeneratedBefore=@{}
foreach($taskFile in Get-ChildItem -LiteralPath $taskBuild -Filter '*.cpp' -File){
 $taskGeneratedBefore[$taskFile.FullName]=@{Hash=(Get-FileHash -LiteralPath $taskFile.FullName).Hash;Time=$taskFile.LastWriteTimeUtc}
}
$taskHooks=Get-Content (Join-Path $taskRoot 'iron_man/src/IronMan_hooks.cpp') -Raw
$taskHooks='#include "bridge.h"'+"`n"+'#include "tick_clock.h"'+"`n"+$taskHooks
$taskHooks='#include "guest_probe.h"'+"`n"+$taskHooks
$taskHooks='#include "simulation_trace.h"'+"`n"+$taskHooks
$taskHooks=$taskHooks.Replace('extern "C" REX_FUNC(__imp__sub_822EDB20);','extern "C" REX_FUNC(__imp__sub_822EDB20);'+"`n"+'extern "C" REX_FUNC(Stage8ProfiledUpdate);')
$taskHooks=$taskHooks.Replace('__imp__sub_822EDB20(ctx, base);','if(ironman_probe::Enabled() || Stage8ManualTelemetryActive()) Stage8ProfiledUpdate(ctx,base); else __imp__sub_822EDB20(ctx, base);')
$taskHooks=$taskHooks.Replace('const double bounded = std::clamp(elapsed, 0.0, 1.0 / 20.0);','const double bounded = ironman_tick::Smooth(std::clamp(elapsed, 0.0, 1.0 / 20.0),first);')
$taskHooks=$taskHooks.Replace('StoreGuestFloat(base, kFrameDelta, delta);','ironman_tick::Publish(base,delta);')
$taskHooks=$taskHooks.Replace('const float delta = realtime','float delta = realtime')
$taskHooks=$taskHooks.Replace('state.written = delta;', 'if(ironman_tick::SafeSimulation()) delta=std::clamp(std::isfinite(delta)?delta:0.0f,0.0f,1.0f/60.0f); state.written = delta;')
$taskHooks=$taskHooks.Replace('if (first) state.report = now;', 'if (first) { state.report = now; REXGPU_INFO("STAGE8_SIMULATION safe_fixed60={} max_step_ms=16.667",ironman_tick::SafeSimulation()); }')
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
  Stage8Hook(0x82321210,args,uint32_t(ctx.lr),nullptr,0);
'@)
$taskHooks=$taskHooks.Replace('REX_HOOK_RAW(sub_822EDB20) {','REX_HOOK_RAW(sub_822EDB20) { Stage8GuestScope timing(0x822EDB20);')
$taskHooks=$taskHooks.Replace('REX_HOOK_RAW(sub_82551218) {','REX_HOOK_RAW(sub_82551218) { Stage8GuestScope timing(0x82551218);')
$taskHooks=$taskHooks.Replace('Stage8GuestScope timing(0x82551218);','Stage8GuestScope timing(0x82551218); ironman_tick::Check(base,0x82551218);')
[IO.File]::WriteAllText((Join-Path $taskBuild 'playable_hooks.cpp'),$taskHooks)
$taskText=[Text.StringBuilder]::new()
[void]$taskText.AppendLine('#include "bridge.h"')
[void]$taskText.AppendLine('#include "tick_clock.h"')
[void]$taskText.AppendLine('#include "simulation_trace.h"')
[void]$taskText.AppendLine('#include <rex/ppc/hook.h>')
[void]$taskText.AppendLine('extern "C" REX_FUNC(IronManObserveActorStateTransition);')
[void]$taskText.AppendLine('extern "C" REX_FUNC(Stage8PacedLoading);')
foreach($taskHook in (Get-Content (Join-Path $taskRoot 'native_renderer_recomp/hook_catalog.json') -Raw|ConvertFrom-Json).hooks){
    if($taskHook.symbol -eq 'sub_82321210'){continue}
    $taskPayload=if($taskHook.symbol -in 'sub_82327460','sub_82327540'){'(ctx.r5.u32 && ctx.r6.u32 <= 256) ? base + ctx.r5.u32 : nullptr'}else{'nullptr'}
    $taskBytes=if($taskHook.symbol -in 'sub_82327460','sub_82327540'){'ctx.r6.u32 <= 256 ? ctx.r6.u32*16 : 0'}else{'0'}
    $taskTiming=if($taskHook.symbol -in 'sub_822EE610','sub_82326948','sub_82320318'){"Stage8GuestScope timing($($taskHook.address));"}else{''}
    [void]$taskText.AppendLine(@"
extern "C" REX_FUNC(__imp__$($taskHook.symbol));
REX_HOOK_RAW($($taskHook.symbol)) {
 $taskTiming
 const uint32_t args[]={ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32,ctx.r10.u32};
 Stage8Hook($($taskHook.address),args,uint32_t(ctx.lr),$taskPayload,$taskBytes);
 __imp__$($taskHook.symbol)(ctx,base);
}
"@)
}
$taskExisting=@((Get-Content (Join-Path $taskRoot 'native_renderer_recomp/hook_catalog.json') -Raw|ConvertFrom-Json).hooks.symbol)
foreach($taskConsumer in @('sub_8223DE60','sub_822944C8','sub_822F0660','sub_8224E3D0','sub_822160B0','sub_822192B8','sub_821FDE80','sub_822DEC30','sub_822BD9A8','sub_8224AE18','sub_82209D88','sub_8224D680','sub_822ADD98','sub_8210AF40','sub_8229B1D0','sub_822A8FB8','sub_822C1D68')){
 if($taskConsumer -in $taskExisting){continue}
 $taskPC=$taskConsumer.Replace('sub_','0x')
 $taskObserve=if($taskConsumer -in 'sub_822160B0','sub_822192B8'){'const uint32_t entity=ctx.r3.u32;'}else{''}
 $taskAfter=if($taskObserve){"ironman_sim::Entity(base,entity,$taskPC);"}else{''}
 [void]$taskText.AppendLine("extern `"C`" REX_FUNC(__imp__$taskConsumer); REX_HOOK_RAW($taskConsumer) { $taskObserve ironman_tick::Check(base,$taskPC); __imp__$taskConsumer(ctx,base); $taskAfter }")
}
[void]$taskText.Replace('__imp__sub_8210AF40(ctx,base);','Stage8PacedLoading(ctx,base);')
# Observe the existing state-setter boundary without replacing its tick check
# or registering a second hook. Generated guest title units stay untouched.
if(!$taskText.ToString().Contains('__imp__sub_822C1D68(ctx,base);')){throw 'State transition observation anchor changed'}
[void]$taskText.Replace('__imp__sub_822C1D68(ctx,base);','IronManObserveActorStateTransition(ctx,base);')
[IO.File]::WriteAllText((Join-Path $taskBuild 'guest_hooks.cpp'),$taskText.ToString())
# Unit numbering is a codegen partitioning detail, not an ABI. Discover
# each required routine uniquely, then use the aggregate declaration header.
$taskUnits = @{}
foreach ($unit in Get-ChildItem (Join-Path $taskRoot 'iron_man/generated/default') -Filter 'IronMan_recomp.*.cpp') {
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
$taskLoader=[regex]::Match((Read-GeneratedUnit sub_8210AF40),'(?ms)^DEFINE_REX_FUNC\(sub_8210AF40\) \{.*?^\}').Value
$taskDeadline='ctx.f31.f64 = f64(f32(ctx.f0.f64 + ctx.f13.f64));'
if(!$taskLoader.Contains($taskDeadline)){throw 'Cooperative loading deadline anchor changed'}
$taskLoader=$taskLoader.Replace('DEFINE_REX_FUNC(sub_8210AF40)','extern "C" REX_FUNC(Stage8PacedLoading)').Replace('REX_FUNC_PROLOGUE();','REX_FUNC_PROLOGUE(); ironman_load::Scope loading(base,ctx.r3.u32);').Replace($taskDeadline,'ctx.f31.f64 = f64(f32(ironman_load::Budget(ctx.f0.f64) + ctx.f13.f64));')
$taskLoader=$taskLoader.Replace('sub_8210A2F8(ctx, base);','Stage8StringTable(ctx,base); if(ctx.r3.u32==2) goto loc_8210B4F0;')
$taskLoader=$taskLoader.Replace('sub_82109200(ctx, base);','Stage8AssetConstructor(ctx,base);')
$taskDrain='if (ctx.cr6.lt) goto loc_8210B45C;'
if(!$taskLoader.Contains($taskDrain)){throw 'Resumable loading callback loop anchor changed'}
# Each successful callback has already committed loader+1184. Rejoin the
# original state-machine deadline check between callbacks, never inside one.
$taskLoader=$taskLoader.Replace($taskDrain,'if (ctx.cr6.lt) { if(loading.Expired()) goto loc_8210B4E4; goto loc_8210B45C; }')
$taskLoader=[regex]::Replace($taskLoader,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_load::Chunk chunk('+$m.Groups[2].Value+','+$taskCallee+'); '+$m.Groups[4].Value+' }'
})
[IO.File]::WriteAllText((Join-Path $taskBuild 'Stage8PacedLoading.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "loading_pacer.h"'+"`n"+'extern "C" REX_FUNC(Stage8StringTable); extern "C" REX_FUNC(Stage8AssetConstructor);'+"`n"+$taskLoader)
$taskStrings=[regex]::Match((Read-GeneratedUnit sub_8210A2F8),'(?ms)^DEFINE_REX_FUNC\(sub_8210A2F8\) \{.*?^\}').Value
foreach($taskAnchor in 'ctx.r1.u32 = ea;','loc_8210A398:','ctx.r3.s64 = 1;'){if(!$taskStrings.Contains($taskAnchor)){throw 'String table continuation anchor changed'}}
$taskStrings=$taskStrings.Replace('DEFINE_REX_FUNC(sub_8210A2F8)','extern "C" REX_FUNC(Stage8StringTable)').Replace('ctx.r1.u32 = ea;','ctx.r1.u32 = ea; ironman_load::Strings strings(base,ctx.r3.u32); if(strings.Resume(ctx)) goto loc_8210A398;').Replace('loc_8210A398:','loc_8210A398: if(strings.Yield(ctx)) goto loc_8210A3EC;').Replace('ctx.r3.s64 = 1;','ctx.r3.s64 = strings.Result();')
[IO.File]::WriteAllText((Join-Path $taskBuild 'Stage8StringTable.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "loading_pacer.h"'+"`n"+$taskStrings)
$taskAsset=[regex]::Match((Read-GeneratedUnit sub_82109200),'(?ms)^DEFINE_REX_FUNC\(sub_82109200\) \{.*?^\}').Value
if(!$taskAsset){throw 'Asset constructor anchor missing'}
$taskAsset=$taskAsset.Replace('DEFINE_REX_FUNC(sub_82109200)','extern "C" REX_FUNC(Stage8AssetConstructor)')
$taskAsset=[regex]::Replace($taskAsset,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_load::Chunk chunk('+$m.Groups[2].Value+','+$taskCallee+'); '+$m.Groups[4].Value+' }'
})
[IO.File]::WriteAllText((Join-Path $taskBuild 'Stage8AssetConstructor.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "loading_pacer.h"'+"`n"+$taskAsset)
$taskGpuWait=[regex]::Match((Read-GeneratedUnit sub_823206D8),'(?ms)^DEFINE_REX_FUNC\(sub_823206D8\) \{.*?^\}').Value
if(!$taskGpuWait.Contains('if (!ctx.cr6.eq) goto loc_82320730;')){throw 'GPU fence poll anchor changed'}
$taskGpuWait=$taskGpuWait.Replace('DEFINE_REX_FUNC(sub_823206D8)','extern "C" REX_FUNC(Stage8PacedGpuWait)').Replace('REX_FUNC_PROLOGUE();','REX_FUNC_PROLOGUE(); ironman_wait::Gpu wait(base,ctx.r3.u32);').Replace('if (!ctx.cr6.eq) goto loc_82320730;','if (!ctx.cr6.eq) { wait.Poll(); goto loc_82320730; }')
[IO.File]::WriteAllText((Join-Path $taskBuild 'Stage8PacedGpuWait.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "gpu_wait.h"'+"`n"+$taskGpuWait)
# Keep the generated title units untouched. This optional copy measures each
# direct/virtual call in the main update; normal play uses its original body.
$taskUpdateSource=Read-GeneratedUnit sub_822EDB20
$taskUpdate=[regex]::Match($taskUpdateSource,'(?ms)^DEFINE_REX_FUNC\(sub_822EDB20\) \{.*?^\}').Value
if(!$taskUpdate){throw 'Main update profiling anchor changed'}
$taskUpdate=$taskUpdate.Replace('DEFINE_REX_FUNC(sub_822EDB20)','extern "C" REX_FUNC(Stage8ProfiledUpdate)')
$taskUpdate=[regex]::Replace($taskUpdate,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_probe::Call call('+$m.Groups[2].Value+','+$taskCallee+',ctx.r3.u32); '+$m.Groups[4].Value+' }'
})
$taskUpdate=$taskUpdate.Replace('sub_822EE118(ctx, base);','Stage8ProfiledSceneUpdate(ctx, base);')
[IO.File]::WriteAllText((Join-Path $taskBuild 'profiled_update.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "guest_probe.h"'+"`n"+'extern "C" REX_FUNC(Stage8ProfiledSceneUpdate);'+"`n"+$taskUpdate)
$taskSceneSource=Read-GeneratedUnit sub_822EE118
$taskScene=[regex]::Match($taskSceneSource,'(?ms)^DEFINE_REX_FUNC\(sub_822EE118\) \{.*?^\}').Value
if(!$taskScene){throw 'Scene update profiling anchor changed'}
$taskScene=$taskScene.Replace('DEFINE_REX_FUNC(sub_822EE118)','extern "C" REX_FUNC(Stage8ProfiledSceneUpdate)')
$taskScene=[regex]::Replace($taskScene,'(?m)^(\s*ctx\.lr = (0x[0-9A-Fa-f]+);\r?\n)(\s*)(sub_([0-9A-Fa-f]+)\(ctx, base\);|REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\);)',{
 param($m)
 $taskCallee=if($m.Groups[5].Success){'0x'+$m.Groups[5].Value}else{'ctx.ctr.u32'}
 $m.Groups[1].Value+$m.Groups[3].Value+'{ ironman_probe::Call call('+$m.Groups[2].Value+','+$taskCallee+',ctx.r3.u32); '+$m.Groups[4].Value+' }'
})
[IO.File]::WriteAllText((Join-Path $taskBuild 'profiled_scene_update.cpp'),'#include "IronMan_funcs.h"'+"`n"+'#include "guest_probe.h"'+"`n"+$taskScene)
# Resolve the scene's virtual object-update target without changing normal
# dispatch. These diagnostic copies expose expensive leaf calls inside it.
$taskProbeSpecs=@(
 @{Symbol='sub_82219058';Unit=26;Name='Stage8ProfiledEntity'},
 @{Symbol='sub_82217DA8';Unit=87;Name='Stage8ProfiledObjectWork'},
 @{Symbol='sub_822196A0';Unit=81;Name='Stage8ProfiledTransforms'},
 @{Symbol='sub_82223130';Unit=76;Name='Stage8ProfiledComponent'},
 @{Symbol='sub_822244E0';Unit=4;Name='Stage8ProfiledComponentLeaf'},
 @{Symbol='sub_824B7EA8';Unit=66;Name='Stage8ProfiledRegistration'},
 @{Symbol='sub_82227A08';Unit=55;Name='Stage8ProfiledRegistrationEntries'},
 @{Symbol='sub_8253BD90';Unit=85;Name='Stage8ProfiledWorldBodies'},
 @{Symbol='sub_8253C8B8';Unit=82;Name='Stage8ProfiledWorldConstraints'},
 @{Symbol='sub_82536158';Unit=24;Name='Stage8ProfiledWorldBody'},
 @{Symbol='sub_8259B5D0';Unit=95;Name='Stage8ProfiledBroadphase'},
 @{Symbol='sub_82540830';Unit=87;Name='Stage8ProfiledMotionUpdate'},
 @{Symbol='sub_82540628';Unit=43;Name='Stage8ProfiledMovedBody'},
 @{Symbol='sub_8224F0E0';Unit=90;Name='Stage8ProfiledResourceFactory'},
 @{Symbol='sub_8220E460';Unit=61;Name='Stage8ProfiledEntityFactory'},
 @{Symbol='sub_82552328';Unit=1;Name='Stage8ProfiledCollisionRefresh'},
 @{Symbol='sub_8224DB40';Unit=51;Name='Stage8ProfiledResourceLoad'},
 @{Symbol='sub_8220AFE8';Unit=94;Name='Stage8ProfiledPhysicsLoad'},
 @{Symbol='sub_822DDF98';Unit=7;Name='Stage8ProfiledCommandDrain'},
 @{Symbol='sub_822DE1A8';Unit=74;Name='Stage8ProfiledCommandDispatch'},
 @{Symbol='sub_822EE040';Unit=75;Name='Stage8ProfiledTimedCallbacks'}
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
extern "C" REX_FUNC(Stage8ProfiledEntity);
REX_HOOK_RAW(sub_82219058) {
 const uint32_t entity=ctx.r3.u32;
 if(ironman_probe::Enabled() || Stage8ManualTelemetryActive()) Stage8ProfiledEntity(ctx,base);
 else __imp__sub_82219058(ctx,base);
 ironman_sim::Entity(base,entity);
}
'@.Replace('REX_HOOK_RAW(sub_82219058)',"#include `"guest_probe.h`"`nREX_HOOK_RAW(sub_82219058)"))
[IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),@'

extern "C" REX_FUNC(__imp__sub_82536900);
REX_HOOK_RAW(sub_82536900) {
 ironman_sim::WorldTrace trace(base,ctx.r3.u32,float(ctx.f1.f64));
 __imp__sub_82536900(ctx,base);
}
'@)
[IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),@'

extern "C" REX_FUNC(__imp__sub_8259B5D0);
extern "C" REX_FUNC(Stage8ProfiledBroadphase);
REX_HOOK_RAW(sub_8259B5D0) {
 if(ironman_probe::Enabled()) Stage8ProfiledBroadphase(ctx,base);
 else __imp__sub_8259B5D0(ctx,base);
}
'@)
foreach($taskPhysics in 'sub_825519D8','sub_82553E30'){
 $taskPC=$taskPhysics.Replace('sub_','0x')
 [IO.File]::AppendAllText((Join-Path $taskBuild 'guest_hooks.cpp'),"`nextern `"C`" REX_FUNC(__imp__$taskPhysics); REX_HOOK_RAW($taskPhysics) { ctx.f1.f64=ironman_sim::PhysicsDelta(float(ctx.f1.f64),$taskPC); __imp__$taskPhysics(ctx,base); }`n")
}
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
      if(outer) Stage8CpuMetric(7, std::chrono::duration<double,std::milli>(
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
[IO.File]::WriteAllText((Join-Path $taskBuild 'native_dxbc_translator.cpp'),$taskTranslator)
$taskOm=Get-Content (Join-Path $SdkSource 'src/gpu/xenos/pipeline/shader/dxbc_translator_om.cpp') -Raw
[IO.File]::WriteAllText((Join-Path $taskBuild 'native_dxbc_translator_om.cpp'),$taskOm)
# Avoid recompiling unchanged generated wrappers merely because regeneration
# touched their timestamps. This keeps iterative guest-hook builds focused.
foreach($taskFile in Get-ChildItem -LiteralPath $taskBuild -Filter '*.cpp' -File){
 $taskPrevious=$taskGeneratedBefore[$taskFile.FullName]
 if($taskPrevious -and (Get-FileHash -LiteralPath $taskFile.FullName).Hash -eq $taskPrevious.Hash){$taskFile.LastWriteTimeUtc=$taskPrevious.Time}
}
