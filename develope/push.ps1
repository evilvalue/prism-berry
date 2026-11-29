param(
    [string] $Selection = "",
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]] $Rest
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$python = $env:BERRY_PYTHON
if (-not $python) {
    $python = (Get-Command python -ErrorAction SilentlyContinue).Source
}
if (-not $python) {
    throw "Python не найден. Укажи BERRY_PYTHON в develope/.env или установи Python."
}
$extra = @()
if ($Selection) {
    $extra += @("--selection", $Selection)
}
& $python (Join-Path $here "push.py") @extra @Rest
exit $LASTEXITCODE
