# Runs smokes under the Khronos validation layer (with synchronization validation) and
# fails when it reports anything. Nothing is filtered: a message is fixed at its cause.
$script:VulkanValidationVariables = @("VK_INSTANCE_LAYERS", "VK_LAYER_PATH", "VK_KHRONOS_VALIDATION_VALIDATE_SYNC",
    "VK_KHRONOS_VALIDATION_REPORT_FLAGS", "VK_KHRONOS_VALIDATION_ENABLE_MESSAGE_LIMIT")
$script:VulkanValidationSaved = $null

# Returns whether the layer was found and enabled for the child processes that follow.
function Enable-VulkanValidation {
    $Manifests = @()
    if ($env:VULKAN_SDK) { $Manifests += Join-Path $env:VULKAN_SDK "Bin\VkLayer_khronos_validation.json" }
    foreach ($Key in @("HKLM:\SOFTWARE\Khronos\Vulkan\ExplicitLayers", "HKCU:\SOFTWARE\Khronos\Vulkan\ExplicitLayers")) {
        if (Test-Path $Key) { $Manifests += @((Get-Item $Key).Property | Where-Object { $_ -like "*VkLayer_khronos_validation.json" }) }
    }
    $Manifest = $Manifests | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (!$Manifest) {
        Write-Warning "VulkanValidationV1 state=unavailable: VK_LAYER_KHRONOS_validation is not installed, so Vulkan validation errors were NOT checked."
        return $false
    }
    $Layer = (Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json).layer
    $script:VulkanValidationSaved = @{}
    foreach ($Name in $script:VulkanValidationVariables) { $script:VulkanValidationSaved[$Name] = [Environment]::GetEnvironmentVariable($Name) }
    $env:VK_INSTANCE_LAYERS = "VK_LAYER_KHRONOS_validation"
    $env:VK_LAYER_PATH = Split-Path $Manifest
    $env:VK_KHRONOS_VALIDATION_VALIDATE_SYNC = "true"
    # "info" makes the layer print the status line that proves it is active.
    $env:VK_KHRONOS_VALIDATION_REPORT_FLAGS = "error,warn,info"
    $env:VK_KHRONOS_VALIDATION_ENABLE_MESSAGE_LIMIT = "false"
    Write-Host "VulkanValidationV1 state=enabled api=$($Layer.api_version) implementation=$($Layer.implementation_version) manifest=$Manifest"
    return $true
}

function Restore-VulkanValidation {
    if ($null -eq $script:VulkanValidationSaved) { return }
    foreach ($Name in $script:VulkanValidationVariables) { [Environment]::SetEnvironmentVariable($Name, $script:VulkanValidationSaved[$Name]) }
    $script:VulkanValidationSaved = $null
}

function Assert-VulkanValidationClean([string[]]$Output, [string]$Label) {
    $Log = $Output -join "`n"
    if ($Log -notmatch "CURRENT-VALIDATION-ENABLED[^\[]*?\n\s+- Synchronization") {
        throw "[$Label] The Vulkan validation layer was enabled but did not report itself active with synchronization validation."
    }
    $Messages = [regex]::Matches($Log, "Validation (?:Error|Warning): \[ (\S+)")
    if ($Messages.Count -gt 0) {
        $Summary = ($Messages | Group-Object { $_.Groups[1].Value } | ForEach-Object { "$($_.Name) x$($_.Count)" }) -join ", "
        throw "[$Label] The Vulkan validation layer reported $($Messages.Count) messages: $Summary"
    }
    Write-Host "VulkanValidationV1 state=clean label=$Label messages=0"
}

# Invoke-BoundedProcess for a Vulkan child, checked when the layer is enabled.
function Invoke-VulkanSmoke([string]$FilePath, [string[]]$Arguments, [string]$Label, [int]$TimeoutSeconds) {
    $Result = Invoke-BoundedProcess -FilePath $FilePath -Arguments $Arguments -Label $Label -TimeoutSeconds $TimeoutSeconds
    if ($null -ne $script:VulkanValidationSaved -and !$Result.TimedOut -and $Result.ExitCode -eq 0) {
        Assert-VulkanValidationClean $Result.Output $Label
    }
    return $Result
}
