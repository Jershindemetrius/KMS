$w = New-Object -ComObject WScript.Shell
$paths = @(
    "$env:APPDATA\Microsoft\Windows\Start Menu",
    "$env:ProgramData\Microsoft\Windows\Start Menu"
)
Get-ChildItem -Path $paths -Recurse -Filter "*Karunya*.lnk" -ErrorAction SilentlyContinue | ForEach-Object {
    $sc = $w.CreateShortcut($_.FullName)
    [PSCustomObject]@{
        Name = $_.Name
        Folder = $_.DirectoryName
        Target = $sc.TargetPath
        Arguments = $sc.Arguments
    }
} | Format-List
