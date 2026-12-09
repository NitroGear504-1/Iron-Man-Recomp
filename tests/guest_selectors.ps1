# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../scripts/Guest-Selectors.ps1"

function Assert-Rejected([string]$Name, [string]$Message, [scriptblock]$Check) {
    try {
        $null = & $Check
    } catch {
        if ($_.Exception.Message -notlike "*$Message*") { throw }
        return
    }
    throw "Fixture was accepted: $Name"
}

# Invented addresses, registers and statements; never use title code here.
$fixture = @'
DEFINE_REX_FUNC(sub_81000000) {
    REX_FUNC_PROLOGUE();
loc_81000000:
    // cmpwi cr2,r7,0
    ctx.cr2.Compare<i32>(ctx.r7.s32, 0, ctx.xer);
    // bne cr2,0x81000000
    if (!ctx.cr2.eq) goto loc_81000000;
    // bl 0x81001000
    ctx.lr = 0x8100000C;
    sub_81001000(ctx, base);
    // blr
    return;
}
'@ -replace '(?m)^ {4}', [string][char]9

function Convert-Fixture([string]$Source) {
    $routine = Read-GuestRoutine $Source sub_81000000
    $edge = Get-GuestEdge $routine 0x81000004L bne 0x81000000L 2
    [void](Get-GuestDirectCall $routine 0x81000008L 0x81001000L)
    Add-GuestEdgeAction $routine $edge 'synthetic.Poll();'
    Complete-GuestRoutine $routine SyntheticWait
}

foreach ($lineEnding in "`n", "`r`n") {
    $source = $fixture -replace '\r?\n', $lineEnding
    $expected = $source.Replace('DEFINE_REX_FUNC(sub_81000000)', 'extern "C" REX_FUNC(SyntheticWait)').
        Replace('if (!ctx.cr2.eq) goto loc_81000000;', 'if (!ctx.cr2.eq) { synthetic.Poll(); goto loc_81000000; }')
    if ((Convert-Fixture $source) -cne $expected -or (Convert-Fixture $source) -cne $expected) {
        throw 'Nondeterministic output or an edit outside the selected edge.'
    }
}

Assert-Rejected 'missing definition' 'one generated definition' { Convert-Fixture ($fixture.Replace('sub_81000000', 'sub_81000040')) }
Assert-Rejected 'ambiguous definition' 'one generated definition' { Convert-Fixture ($fixture + "`n" + $fixture) }
Assert-Rejected 'missing label' 'invalid local destination' { Convert-Fixture ($fixture.Replace('loc_81000000:', '')) }
Assert-Rejected 'duplicate label' 'duplicate label' { Convert-Fixture ($fixture.Replace('loc_81000000:', "loc_81000000:`nloc_81000000:")) }
Assert-Rejected 'shifted branch' 'shifted call site' { Convert-Fixture ($fixture.Replace('// cmpwi', "// nop`n`t// cmpwi")) }
Assert-Rejected 'wrong linked PC' 'shifted call site' { Convert-Fixture ($fixture.Replace('0x8100000C;', '0x81000010;')) }
Assert-Rejected 'wrong branch operand' 'invalid bne site' { Convert-Fixture ($fixture.Replace('bne cr2', 'bne cr3')) }
Assert-Rejected 'wrong generated predicate' 'invalid statement' { Convert-Fixture ($fixture.Replace('!ctx.cr2.eq', 'ctx.cr2.eq')) }
Assert-Rejected 'wrong generated destination' 'invalid statement' { Convert-Fixture ($fixture.Replace('goto loc_81000000;', 'goto loc_81000008;')) }
Assert-Rejected 'wrong statement count' 'invalid bne site' { Convert-Fixture ($fixture.Replace('goto loc_81000000;', "goto loc_81000000;`n`treturn;")) }
Assert-Rejected 'wrong call operand' 'invalid statement' { Convert-Fixture ($fixture.Replace('sub_81001000(ctx, base);', 'sub_81000008(ctx, base);')) }
Assert-Rejected 'duplicate direct call' 'Expected one call' {
    Convert-Fixture ($fixture.Replace("// blr", "// bl 0x81001000`n`tctx.lr = 0x81000010;`n`tsub_81001000(ctx, base);`n`t// blr"))
}
'Passed deterministic LF and CRLF edge fixtures and all 12 selector rejection fixtures.'
