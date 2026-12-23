# SE OpenOS read-only Apple USB presence check.
# This queries only Windows Plug-and-Play device metadata.
# It never reads phone files, identifiers/serials, backups, messages, photos,
# contacts, keychain data, or app contents. It never writes to the device.
$ErrorActionPreference = 'Stop'
Write-Host ''
Write-Host 'SE OpenOS — Read-only USB diagnostic' -ForegroundColor Cyan
Write-Host 'No backup, personal-data access, erase, restore, jailbreak, or firmware write.'
Write-Host ''

if (-not (Get-Command Get-PnpDevice -ErrorAction SilentlyContinue)) {
    Write-Host 'RESULT: Windows Get-PnpDevice is not available on this PC.' -ForegroundColor Yellow
    Write-Host 'No device query was made. This tool does not install drivers or software.'
    exit 2
}

try {
    # Deliberately select only friendly name, status, and class. Do not display
    # InstanceId because USB instance IDs can contain a device serial number.
    $appleDevices = @(
        Get-PnpDevice -PresentOnly |
            Where-Object {
                ($_.FriendlyName -match 'Apple.*(Mobile|iPhone|iPad|Recovery|iBoot)') -or
                ($_.Manufacturer -match '^Apple') -or
                ($_.FriendlyName -match 'iPhone.*USB')
            } |
            Select-Object -Property FriendlyName, Status, Class
    )

    if ($appleDevices.Count -eq 0) {
        Write-Host 'RESULT: No recognized Apple USB device is currently visible.' -ForegroundColor Yellow
        Write-Host 'Possible causes: cable/port, device not unlocked/trusted, or Apple USB driver not installed.'
        Write-Host 'This result does not prove the phone is faulty.'
        exit 1
    }

    Write-Host 'RESULT: Apple-related PnP metadata found:' -ForegroundColor Green
    $appleDevices | Format-Table -AutoSize
    Write-Host 'Identity and iOS version are NOT verified by this read-only check.'
    Write-Host 'No serial number, unique device ID, or personal content was displayed or saved.'
    exit 0
}
catch {
    Write-Host ('RESULT: Read-only PnP query failed: ' + $_.Exception.Message) -ForegroundColor Red
    Write-Host 'No repair, driver install, or device modification was attempted.'
    exit 3
}
