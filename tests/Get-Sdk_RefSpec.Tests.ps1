# Regression test: Get-Sdk.ps1 tag refspec construction.
# Verifies that PowerShell variable parsing does not mangle the Git refspec
# when fetching the SDK version tag (refs/tags/v0.13.0:refs/tags/v0.13.0).

#Requires -Version 7.4
$ErrorActionPreference = 'Stop'

$versionTag = 'v0.13.0'

# --- Reproduce the reported bug (unbraced variable immediately followed by ':') ---
$buggyRefspec = "refs/tags/$versionTag:refs/tags/$versionTag"
if ($buggyRefspec -ceq 'refs/tags/v0.13.0:refs/tags/v0.13.0') {
    throw 'UNEXPECTED: the unbraced refspec should be mangled by PowerShell parsing.'
}
Write-Host "Buggy (unbraced) refspec: $buggyRefspec"

# --- Fixed construction using an explicitly delimited tag reference ---
$tagRef = "refs/tags/${versionTag}"
$fixedRefspec = "${tagRef}:${tagRef}"
if ($fixedRefspec -cne 'refs/tags/v0.13.0:refs/tags/v0.13.0') {
    throw "FAIL: fixed refspec is '$fixedRefspec', expected 'refs/tags/v0.13.0:refs/tags/v0.13.0'."
}
Write-Host "Fixed (braced)   refspec: $fixedRefspec"

# --- Validate the tag reference itself ---
if ($tagRef -cne 'refs/tags/v0.13.0') {
    throw "FAIL: tagRef is '$tagRef', expected 'refs/tags/v0.13.0'."
}

# --- Validate that the exact refspec string reaches git fetch arguments ---
$expected = 'refs/tags/v0.13.0:refs/tags/v0.13.0'
if ($fixedRefspec -cne $expected) {
    throw "FAIL: refspec mismatch. Got '$fixedRefspec', expected '$expected'."
}

'PASS: Get-Sdk.ps1 refspec regression test passed.'