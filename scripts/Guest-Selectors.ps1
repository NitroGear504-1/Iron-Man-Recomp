# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
# Narrow reader for the pinned SDK's DEFINE_REX_FUNC output. A disassembly
# comment starts an instruction even when codegen fuses its C++ with a
# neighbor (BuilderContext::ConsumeNext still emits the second comment).
# The entry and local labels establish PCs; emitted links cross-check them.
function Read-GuestRoutine([string]$Source, [string]$Symbol) {
    $definitions = [regex]::Matches($Source, '(?ms)^DEFINE_REX_FUNC\(' + [regex]::Escape($Symbol) + '\) \{\r?\n.*?^\}')
    if ($definitions.Count -ne 1 -or $Symbol -cnotmatch '^sub_([0-9A-F]{8})$') {
        throw "Expected one generated definition for $Symbol."
    }
    $pc = [Convert]::ToInt64($Matches[1], 16)
    $body = $definitions[0].Value
    $separator = [regex]::Match($body, '\r?\n').Value
    if ($body -match '\r\n' -and $body -match '(?<!\r)\n') { throw "Mixed line endings in $Symbol." }
    $lines = $body -split '\r?\n'
    if ($lines[1].Trim() -cne 'REX_FUNC_PROLOGUE();') { throw "Invalid prologue in $Symbol." }
    $sites = @{}
    $labels = @{}
    $site = $null
    for ($i = 2; $i -lt $lines.Count - 1; $i++) {
        if ($lines[$i] -cmatch '^loc_([0-9A-F]{8}):$') {
            $address = [Convert]::ToInt64($Matches[1], 16)
            if ($address -lt $pc -or $address % 4 -ne 0 -or $labels.ContainsKey($address) -or
                $lines[$i + 1] -cnotmatch '^\t// ') {
                throw "Invalid or duplicate label in $Symbol at line $($i + 1)."
            }
            # The emitter can omit unreachable blocks; never count across a gap.
            $pc = $address
            $labels.Add($pc, $i)
        } elseif ($lines[$i] -cmatch '^\t// ([a-z][a-z0-9_.]*)(?: (.*))?$') {
            $site = @{
                Pc = $pc
                Op = $Matches[1]
                Args = ([string]$Matches[2]).Trim()
                Statements = [Collections.Generic.List[int]]::new()
            }
            $sites.Add($pc, $site)
            $pc += 4
        } elseif ($site) {
            if ($lines[$i] -cmatch '^\tctx\.lr = 0x([0-9A-F]{8});$' -and [Convert]::ToInt64($Matches[1], 16) -ne $pc) {
                throw "Shifted call site near $('0x{0:X8}' -f $site.Pc) in $Symbol."
            }
            $site.Statements.Add($i)
        }
    }
    @{ Symbol = $Symbol; Lines = $lines; Separator = $separator; Sites = $sites; Labels = $labels }
}

function Get-GuestSite($Routine, [long]$Pc, [string]$Op, [string]$Operands, [int]$StatementCount = 1) {
    $site = $Routine.Sites[$Pc]
    if (!$site -or $site.Op -cne $Op -or $site.Args -cne $Operands -or $site.Statements.Count -ne $StatementCount) {
        throw ('{0}: missing, shifted or invalid {1} site at 0x{2:X8}.' -f $Routine.Symbol, $Op, $Pc)
    }
    $site
}

function Get-GuestLabel($Routine, [long]$Pc) {
    if (!$Routine.Labels.ContainsKey($Pc) -or !$Routine.Sites.ContainsKey($Pc)) {
        throw ('{0}: invalid local destination 0x{1:X8}.' -f $Routine.Symbol, $Pc)
    }
    'loc_{0:X8}' -f $Pc
}

function Get-GuestStatement($Routine, $Site, [string]$Pattern, [int]$Index = 0) {
    $match = [regex]::Match($Routine.Lines[$Site.Statements[$Index]], '^\t(?:' + $Pattern + ')$')
    if (!$match.Success) {
        throw ('{0}: invalid statement at 0x{1:X8}.' -f $Routine.Symbol, $Site.Pc)
    }
    $match
}

function Get-GuestEdge($Routine, [long]$Pc, [string]$Op, [long]$Target, [int]$Cr = 6) {
    $label = Get-GuestLabel $Routine $Target
    $targetOperand = '0x{0:x8}' -f $Target
    if ($Op -ceq 'b') {
        $site = Get-GuestSite $Routine $Pc $Op $targetOperand
        $jump = Get-GuestStatement $Routine $site ('goto ' + $label + ';')
    } else {
        $site = Get-GuestSite $Routine $Pc $Op "cr$Cr,$targetOperand"
        $predicate = @{ blt = 'lt'; beq = 'eq'; bne = '!eq'; ble = '!gt' }[$Op]
        $negate = if ($predicate.StartsWith('!')) { '!' } else { '' }
        $condition = '{0}ctx.cr{1}.{2}' -f $negate, $Cr, $predicate.TrimStart('!')
        $jump = Get-GuestStatement $Routine $site ('if \(' + [regex]::Escape($condition) + '\) (?<jump>goto ' + $label + ';)')
    }
    @{ Index = $site.Statements[0]; Match = $jump; Label = $label }
}

function Add-GuestEdgeAction($Routine, $Edge, [string]$Action) {
    # Keep the qualification and existing jump from the selected local source.
    $jump = $Edge.Match.Groups['jump']
    if (!$jump.Success) { throw 'A taken-edge action needs a conditional branch.' }
    $Routine.Lines[$Edge.Index] = $Edge.Match.Value.Insert($jump.Index + $jump.Length, ' }').Insert($jump.Index, "{ $Action ")
}

function Complete-GuestRoutine($Routine, [string]$Wrapper, [string]$Prologue = '') {
    $Routine.Lines[0] = 'extern "C" REX_FUNC(' + $Wrapper + ') {'
    $Routine.Lines[1] += $Prologue
    $Routine.Lines -join $Routine.Separator
}


function Get-GuestDirectCall($Routine, [long]$Pc, [long]$Target) {
    $operand = '0x{0:x8}' -f $Target
    $calls = @($Routine.Sites.Values | Where-Object { $_.Op -ceq 'bl' -and $_.Args -ceq $operand })
    if ($calls.Count -ne 1) { throw "Expected one call to $operand in $($Routine.Symbol)." }
    $site = Get-GuestSite $Routine $Pc bl $operand 2
    $name = 'sub_{0:X8}' -f $Target
    [void](Get-GuestStatement $Routine $site ('ctx\.lr = 0x{0:X8};' -f ($Pc + 4)))
    [void](Get-GuestStatement $Routine $site ($name + '\(ctx, base\);') 1)
    $site.Statements[1]
}

function Assert-GuestWordLoad($Routine, [long]$Pc, [int]$Register, [int]$Base, [int]$Offset) {
    $site = Get-GuestSite $Routine $Pc lwz "r$Register,$Offset(r$Base)"
    [void](Get-GuestStatement $Routine $site ('ctx\.r{0}\.u64 = REX_LOAD_U32\(ctx\.r{1}\.u32 \+ {2}\);' -f $Register, $Base, $Offset))
}

function Assert-GuestIntCompare($Routine, [long]$Pc, [int]$Register, [string]$Op, [int]$Operand) {
    $rhs = if ($Op -ceq 'cmplw') { "r$Operand" } else { "$Operand" }
    $site = Get-GuestSite $Routine $Pc $Op "cr6,r$Register,$rhs"
    $type = if ($Op -ceq 'cmpwi') { 'i32' } else { 'u32' }
    $view = if ($Op -ceq 'cmpwi') { 's32' } else { 'u32' }
    $value = if ($Op -ceq 'cmplw') { "ctx\.r$Operand\.u32" } else { "$Operand" }
    [void](Get-GuestStatement $Routine $site ('ctx\.cr6\.Compare<{0}>\(ctx\.r{1}\.{2}, {3}, ctx\.xer\);' -f $type, $Register, $view, $value))
}

function Convert-GuestLoader([string]$Source) {
    $routine = Read-GuestRoutine $Source sub_8210AF40
    # Deadline add: wrap only the original budget operand, leaving the
    # original destination, clock operand, and float rounding intact.
    $deadline = Get-GuestSite $routine 0x8210AFB4L fadds 'f31,f0,f13'
    $adds = @($routine.Sites.Values | Where-Object { $_.Op -ceq $deadline.Op -and $_.Args -ceq $deadline.Args })
    if ($adds.Count -ne 1) { throw 'Ambiguous loader deadline.' }
    $sum = Get-GuestStatement $routine $deadline 'ctx\.f(?<dst>\d+)\.f64 = f64\(f32\((?<budget>ctx\.f(?<lhs>\d+)\.f64) \+ ctx\.f(?<rhs>\d+)\.f64\)\);'
    $operands = 'f{0},f{1},f{2}' -f $sum.Groups['dst'].Value, $sum.Groups['lhs'].Value, $sum.Groups['rhs'].Value
    if ($operands -cne $deadline.Args) {
        throw 'Loader deadline register mismatch.'
    }
    $earlyExit = Get-GuestEdge $routine 0x8210AFACL beq 0x8210B4F0L

    # The taken loop edge follows the cursor commit, constructor call and
    # success gate. Expiry uses the existing fall-through state-machine edge.
    [void](Get-GuestLabel $routine 0x8210B488L)
    $commit = Get-GuestSite $routine 0x8210B48CL stw 'r5,1184(r31)'
    $store = Get-GuestStatement $routine $commit 'REX_STORE_U32\(ctx\.r(?<base>\d+)\.u32 \+ (?<offset>\d+), ctx\.r(?<value>\d+)\.u32\);'
    $operands = 'r{0},{1}(r{2})' -f $store.Groups['value'].Value, $store.Groups['offset'].Value, $store.Groups['base'].Value
    if ($operands -cne $commit.Args) {
        throw 'Loader cursor commit operand mismatch.'
    }
    [void](Get-GuestEdge $routine 0x8210B490L beq 0x8210B4B8L)
    $assetCall = Get-GuestDirectCall $routine 0x8210B498L 0x82109200L
    Assert-GuestIntCompare $routine 0x8210B4A0L 11 cmplwi 0
    [void](Get-GuestEdge $routine 0x8210B4A4L beq 0x8210B124L)
    Assert-GuestIntCompare $routine 0x8210B4ACL 30 cmplw 23
    $loop = Get-GuestEdge $routine 0x8210B4B0L blt 0x8210B45CL
    $next = Get-GuestEdge $routine 0x8210B4B4L b 0x8210B4E4L
    Assert-GuestWordLoad $routine 0x8210B4E4L 11 31 1172
    Assert-GuestIntCompare $routine 0x8210B4E8L 11 cmplwi 0
    [void](Get-GuestEdge $routine 0x8210B4ECL bne 0x8210AFF0L)
    $stringCall = Get-GuestDirectCall $routine 0x8210B248L 0x8210A2F8L

    $operand = $sum.Groups['budget']
    $routine.Lines[$deadline.Statements[0]] = $sum.Value.Insert($operand.Index + $operand.Length, ')').Insert($operand.Index, 'ironman_load::Budget(')
    Add-GuestEdgeAction $routine $loop ('if(loading.Expired()) ' + $next.Match.Value.Trim())
    $routine.Lines[$assetCall] = $routine.Lines[$assetCall].Replace('sub_82109200', 'IronManAssetConstructor').Replace('ctx, base', 'ctx,base')
    $routine.Lines[$stringCall] = $routine.Lines[$stringCall].Replace('sub_8210A2F8', 'IronManStringTable').Replace('ctx, base', 'ctx,base') +
        ' if(ctx.r3.u32==2) goto ' + $earlyExit.Label + ';'
    Complete-GuestRoutine $routine IronManPacedLoading ' ironman_load::Scope loading(base,ctx.r3.u32);'
}

function Assert-GuestStackRestore($Routine, [long]$Pc, [int]$FrameSize) {
    $site = Get-GuestSite $Routine $Pc addi "r1,r1,$FrameSize"
    [void](Get-GuestStatement $Routine $site ('ctx\.r1\.s64 = ctx\.r1\.s64 \+ {0};' -f $FrameSize))
}

function Get-GuestAssignment($Routine, $Site, [string]$Destination, [string]$Value, [int]$Index = 0) {
    $assignment = Get-GuestStatement $Routine $Site '(?<dst>ctx\.[a-z]+\d+\.[a-z]\d+) = (?<value>[^;]+);' $Index
    if ($assignment.Groups['dst'].Value -cne $Destination -or $assignment.Groups['value'].Value -cne $Value) {
        throw ('{0}: invalid assignment operands at 0x{1:X8}.' -f $Routine.Symbol, $Site.Pc)
    }
    $assignment
}

function Convert-GuestStrings([string]$Source) {
    $routine = Read-GuestRoutine $Source sub_8210A2F8
    # Resume only after stack setup. Check both the saved stack value and
    # the updated stack pointer; neither belongs to the host continuation.
    $frameSize = 112
    $frame = Get-GuestSite $routine 0x8210A300L stwu "r1,-$FrameSize(r1)" 3
    [void](Get-GuestStatement $routine $frame ('ea = -{0} \+ ctx\.r1\.u32;' -f $frameSize))
    [void](Get-GuestStatement $routine $frame 'REX_STACK_STORE_U32\(ea, ctx\.r1\.u32\);' 1)
    $stack = Get-GuestAssignment $routine $frame 'ctx.r1.u32' 'ea' 2
    [void](Get-GuestEdge $routine 0x8210A318L ble 0x8210A3ECL)
    [void](Get-GuestEdge $routine 0x8210A358L blt 0x8210A3ECL)
    [void](Get-GuestDirectCall $routine 0x8210A38CL 0x82273F08L)
    Assert-GuestIntCompare $routine 0x8210A390L 29 cmpwi 0
    $empty = Get-GuestEdge $routine 0x8210A394L ble 0x8210A3ECL
    Assert-GuestIntCompare $routine 0x8210A3E4L 29 cmplwi 0
    $loop = Get-GuestEdge $routine 0x8210A3E8L bne 0x8210A398L

    # The accepted wrapper instruments both success returns, including the
    # path that found no matching table. Preserve both placements.
    $returns = @($routine.Sites.Values | Where-Object { $_.Op -ceq 'li' -and $_.Args -ceq 'r3,1' } | Sort-Object Pc)
    if ($returns.Count -ne 2 -or $returns[0].Pc -ne 0x8210A348L -or $returns[1].Pc -ne 0x8210A3ECL) {
        throw 'Unexpected string result sites.'
    }
    foreach ($success in $returns) {
        $site = Get-GuestSite $routine $success.Pc li 'r3,1'
        $result = Get-GuestAssignment $routine $site 'ctx.r3.s64' '1'
        Assert-GuestStackRestore $routine ($site.Pc + 4) $frameSize
        $value = $result.Groups['value']
        $routine.Lines[$site.Statements[0]] = $result.Value.Remove($value.Index, $value.Length).Insert($value.Index, 'strings.Result()')
    }
    $routine.Lines[$frame.Statements[2]] = $stack.Value + ' ironman_load::Strings strings(base,ctx.r3.u32); if(strings.Resume(ctx)) goto ' + $loop.Label + ';'
    $routine.Lines[$routine.Labels[0x8210A398L]] += ' if(strings.Yield(ctx)) goto ' + $empty.Label + ';'
    Complete-GuestRoutine $routine IronManStringTable
}

function Convert-GuestGpuWait([string]$Source) {
    $routine = Read-GuestRoutine $Source sub_823206D8
    # The wait edge is the only back edge from the flag test. Its
    # fall-through starts the unmodified stack restore when the flag clears.
    Assert-GuestWordLoad $routine 0x82320730L 11 31 11008
    Assert-GuestIntCompare $routine 0x82320734L 11 cmpwi 0
    $loop = Get-GuestEdge $routine 0x82320738L bne 0x82320730L
    Assert-GuestStackRestore $routine 0x8232073CL 96
    Add-GuestEdgeAction $routine $loop 'wait.Poll();'
    Complete-GuestRoutine $routine IronManPacedGpuWait ' ironman_wait::Gpu wait(base,ctx.r3.u32);'
}
