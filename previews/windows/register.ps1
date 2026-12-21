param([switch]$Uninstall)
$ErrorActionPreference = 'Stop'
$id = '{01F9BE6C-CE53-47C3-BB71-BB97B8BCE461}'
$classes = 'HKCU:\Software\Classes'
$server = "$classes\CLSID\$id"
$handler = "$classes\.dstudio\ShellEx\{e357fccd-a995-4576-b01f-234630154e96}"
if ($Uninstall) {
    if ((Test-Path $handler) -and ((Get-Item $handler).GetValue('') -eq $id)) {
        Remove-Item $handler
    }
    if (Test-Path $server) { Remove-Item $server -Recurse }
} else {
    $dll = (Resolve-Path "$PSScriptRoot\StudioThumbnail.dll").Path
    New-Item "$server\InprocServer32" -Force | Out-Null
    Set-Item "$server\InprocServer32" -Value $dll
    New-ItemProperty "$server\InprocServer32" -Name ThreadingModel -Value Apartment -Force | Out-Null
    New-Item $handler -Force | Out-Null
    Set-Item $handler -Value $id
}
Add-Type -Namespace Studio -Name Shell -MemberDefinition '[System.Runtime.InteropServices.DllImport("shell32.dll")] public static extern void SHChangeNotify(int e, uint flags, System.IntPtr a, System.IntPtr b);'
[Studio.Shell]::SHChangeNotify(0x08000000,0,[IntPtr]::Zero,[IntPtr]::Zero)
