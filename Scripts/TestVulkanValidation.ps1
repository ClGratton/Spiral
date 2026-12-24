# Checks the validation gate itself without a GPU: it must fail on a message, on a silent
# layer and say when the layer is absent.
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "VulkanValidation.ps1")
$Active = @("Validation Information: [ CURRENT-VALIDATION-ENABLED ] | MessageID = 0xfd7b2292", "vkCreateInstance(): Current Validation Enabled:", "  - Core Checks", "  - Synchronization")

function Assert-Rejected([string[]]$Output, [string]$Expected) {
    try { Assert-VulkanValidationClean $Output "self-test" } catch {
        if ("$_" -notlike "*$Expected*") { throw "Unexpected rejection: $_" }
        return
    }
    throw "The gate accepted output that must fail with: $Expected"
}

Assert-VulkanValidationClean $Active "self-test"
Assert-Rejected ($Active + "Validation Error: [ VUID-test ] | MessageID = 0x1") "VUID-test x1"
Assert-Rejected ($Active + "Validation Warning: [ WARN-test ] | MessageID = 0x1") "WARN-test x1"
Assert-Rejected @("[Info] no layer output") "did not report itself active"
Write-Host "Vulkan validation gate self-test passed."
