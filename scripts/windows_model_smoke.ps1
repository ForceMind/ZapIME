# SPDX-License-Identifier: GPL-3.0-only
param([long]$Editor,[long]$Frame,[long]$Sink,[int]$CaptureMessage,[int]$Owner,[switch]$Browser)
# Only use UI Automation on a newly launched isolated settings process in CI.
$ErrorActionPreference='Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    $env:GITHUB_RUN_ID -notmatch '^[0-9]+$' -or $env:GITHUB_RUN_ATTEMPT -notmatch '^[0-9]+$') {
    throw 'Requires a disposable hosted Windows runner'
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,WindowsBase
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class ModelWindow {
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls,string title);
    [DllImport("user32.dll")] public static extern int GetWindowThreadProcessId(IntPtr h,out int id);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr GetProp(IntPtr h,string key);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool AllowSetForegroundWindow(int id);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h,int msg,IntPtr w,IntPtr l);
}
"@
$stage=(Resolve-Path -LiteralPath "$PSScriptRoot/../target/windows-native/Release").Path
$hash=Get-Content -LiteralPath "$stage/current.txt" -TotalCount 1
if ($hash -cnotmatch '^[0-9a-f]{64}$') {throw 'Missing model test host'}
$image=Join-Path $stage "ZapIMEHost-$hash.exe"
if ((Get-FileHash -LiteralPath $image).Hash -ne $hash) {throw 'Unexpected host'}
$label=[guid]::NewGuid().ToString('N')
$scope=Join-Path $env:LOCALAPPDATA "ZapIME/isolated/$label"
if (Test-Path -LiteralPath $scope) {throw 'Scope already exists'}
function Find-ModelWindow {
    [ModelWindow]::FindWindow('ZapIME.LibraryManager',[System.Management.Automation.Language.NullString]::Value)
}
function Wait-ModelWindow([scriptblock]$test,[string]$step) {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    do {
        if ($proc.HasExited) {throw "Manager exited at $step"}
        try {if (& $test) {return}} catch [Windows.Automation.ElementNotAvailableException] {}
        Start-Sleep -Milliseconds 75
    } while ($timer.ElapsedMilliseconds -lt 9000)
    throw "Model page timed out at $step"
}
function Find-ModelElement([string]$id) {
    $match=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty,$id)
    $view.FindFirst([Windows.Automation.TreeScope]::Descendants,$match)
}
function Invoke-ModelButton([string]$id) {
    Wait-ModelWindow { $b=Find-ModelElement $id; $b -and $b.Current.IsEnabled } $id
    (Find-ModelElement $id).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}
function Set-ModelValue([string]$id,[string]$value) {
    Wait-ModelWindow { (Find-ModelElement $id) -ne $null } $id
    (Find-ModelElement $id).GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).SetValue($value)
}
function Send-ModelFixture([string]$request,[string]$json,[switch]$Conversation,[string]$Expected='synthetic question') {
    Wait-ModelWindow { $listener.Pending() } $request
    $client=$listener.AcceptTcpClient()
    try {
        $client.ReceiveTimeout=4000
        $stream=$client.GetStream()
        $r=[IO.StreamReader]::new($stream,[Text.Encoding]::ASCII)
        if ($r.ReadLine() -cne "$request HTTP/1.1") {throw "Unexpected request at $request"}
        $length=0
        while ($line=$r.ReadLine()) {
            if ($line -match '^Content-Length: (\d+)$') {$length=[int]$Matches[1]}
            if ($line -match '^Authorization:') {throw 'Unexpected credential'}
        }
        if ($request.StartsWith('POST')) {
            if ($length -lt 1 -or $length -gt 1024) {throw 'Incorrect sample size'}
            $buffer=[char[]]::new($length)
            if ($r.ReadBlock($buffer,0,$length) -ne $length) {throw 'Incomplete sample'}
            $msg=ConvertFrom-Json -InputObject (-join $buffer)
            if ($msg.model -ne 'synthetic' -or $msg.messages.Count -ne 1) {throw 'Unexpected model'}
            if ($Conversation -and (!$msg.stream -or $msg.messages[0].content -cne $Expected)) {throw 'Unexpected assistant payload'}
        }
        $bytes=[Text.Encoding]::UTF8.GetBytes($json)
        $type=if($Conversation){'text/event-stream'}else{'application/json'}
        $header=[Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK" + [Environment]::NewLine +
            "Connection: close" + [Environment]::NewLine + "Content-Type: $type" + [Environment]::NewLine +
            "Content-Length: " + $bytes.Length + [Environment]::NewLine + [Environment]::NewLine)
        $stream.Write($header,0,$header.Length)
        $stream.Write($bytes,0,$bytes.Length)
    } finally { $client.Dispose() }
}
function Test-AssistantWindow {
    $launch=[Diagnostics.ProcessStartInfo]::new($image,'--assistant 0 0')
    $launch.WorkingDirectory=$stage
    $launch.UseShellExecute=$false
    $launch.Environment['ZAPIME_TEST_LIBRARY_ID']=$label
    $proc=[Diagnostics.Process]::Start($launch)
    $peer=$null
    try {
        Wait-ModelWindow { [ModelWindow]::FindWindow('ZapIME.Assistant','闪电助手') -ne 0 } 'assistant launch'
        $h=[ModelWindow]::FindWindow('ZapIME.Assistant','闪电助手')
        $pidOfAssistant=0
        [void][ModelWindow]::GetWindowThreadProcessId($h,[ref]$pidOfAssistant)
        if($pidOfAssistant -ne $proc.Id){throw 'Unexpected assistant owner'}
        $view=[Windows.Automation.AutomationElement]::FromHandle($h)
        Wait-ModelWindow { (Find-ModelElement 'ChatScope') -and (Find-ModelElement 'ChatQuestion') } 'assistant composer'
        if($listener.Pending() -or (Find-ModelElement 'ChatAttach') -or (Find-ModelElement 'ChatSend').Current.IsEnabled){
            throw 'Unexpected request, attachment or submit at launch'
        }
        Set-ModelValue 'ChatQuestion' 'synthetic question'
        Wait-ModelWindow { (Find-ModelElement 'ChatSend').Current.IsEnabled } 'ready to send'
        $repeat=[Diagnostics.Process]::Start($launch)
        if(!$repeat.WaitForExit(7000) -or $repeat.ExitCode -ne 0 -or $listener.Pending()){
            throw 'Repeated launch must only wake the current assistant'
        }
        Invoke-ModelButton 'ChatSend'
        Send-ModelFixture 'POST /v1/chat/completions' "data: {""choices"":[{""delta"":{""content"":""synthetic answer""},""finish_reason"":""stop""}]}`r`n`r`ndata: [DONE]`r`n`r`n" -Conversation
        Wait-ModelWindow { (Find-ModelElement 'ChatCopy') -and (Find-ModelElement 'ChatInsert') } 'answer actions'
        if((Find-ModelElement 'ChatInsert').Current.IsEnabled -or $listener.Pending()){throw 'Unverified insert or replay'}
        Set-ModelValue 'ChatQuestion' 'follow up'
        Invoke-ModelButton 'ChatSend'
        Wait-ModelWindow { (Find-ModelElement 'ChatReview') -ne $null } 'follow up preview'
        if($listener.Pending()){throw 'Follow up sent before confirmation'}
        $confirm=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty,'发送追问')
        $buttons=[Windows.Automation.AndCondition]::new($confirm,
            [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,[Windows.Automation.ControlType]::Button))
        $review=Find-ModelElement 'ChatReview'
        $review.FindFirst([Windows.Automation.TreeScope]::Descendants,$buttons).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        Wait-ModelWindow { $listener.Pending() } 'follow up received'
        $peer=$listener.AcceptTcpClient()
        $peer.ReceiveTimeout=4000
        $io=$peer.GetStream()
        $reader=[IO.StreamReader]::new($io,[Text.Encoding]::ASCII)
        if($reader.ReadLine() -cne 'POST /v1/chat/completions HTTP/1.1'){throw 'Unexpected follow up path'}
        $len=0
        while($line=$reader.ReadLine()){
            if($line -match '^Content-Length: (\d+)$'){$len=[int]$Matches[1]}
            if($line -match '^Authorization:'){throw 'Unexpected credential'}
        }
        if($len -le 0 -or $len -gt 2048){throw 'Invalid follow up length'}
        $payload=[char[]]::new($len)
        if($reader.ReadBlock($payload,0,$len) -ne $len){throw 'Missing follow up body'}
        $request=ConvertFrom-Json -InputObject (-join $payload)
        if(!$request.stream -or $request.messages.Count -ne 3 -or $request.messages[2].content -cne 'follow up' -or
            $request.messages[0].content -cne 'synthetic question' -or $request.messages[1].content -cne 'synthetic answer'){
            throw 'Wrong follow up scope'
        }
        $chunk=[Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK`r`nContent-Type: text/event-stream`r`nConnection: close`r`n`r`ndata: {""choices"":[{""delta"":{""content"":""partial""}}]}`r`n`r`n")
        $io.Write($chunk,0,$chunk.Length)
        Wait-ModelWindow { (Find-ModelElement 'ChatLive').Current.Name -eq 'partial' } 'live partial text'
        Invoke-ModelButton 'ChatStop'
        Wait-ModelWindow { (Find-ModelElement 'ChatEdit') -ne $null } 'stopped'
        if((Find-ModelElement 'ChatInsert') -or !(Find-ModelElement 'ChatCopy') -or $listener.Pending()){throw 'Unexpected partial actions'}
        Invoke-ModelButton 'ChatClose'
        if(!$proc.WaitForExit(7000) -or $proc.ExitCode -ne 0){throw 'Assistant shutdown'}
        Write-Output 'PASS W13.2 WinUI single assistant, explicit send, follow-up preview, live stream, stop, partial copy only and close'
    } finally {
        if($peer){$peer.Dispose()}
        if(!$proc.HasExited){[void]$proc.CloseMainWindow()}
    }
}
function Wait-ModelSelection([int]$expected,[string]$step) {
    Wait-ModelWindow {
        $e=Find-ModelElement 'ModelDefault'
        if (!$e -or !$e.Current.IsEnabled) {return $false}
        $pattern=$e.GetCurrentPattern([Windows.Automation.SelectionPattern]::Pattern)
        $pattern.Current.GetSelection().Length -eq $expected
    } $step
}
function Test-ModelOverview {
    Wait-ModelWindow {
        $b=Find-ModelElement 'ModelRefresh'
        $b -and $b.Current.IsEnabled -and (Find-ModelElement 'ModelDefault')
    } 'overview'
    foreach ($i in 0..4) {
        if (!(Find-ModelElement "ModelTask$i")) {throw "Missing model task $i"}
    }
    Wait-ModelSelection 1 'saved default selected'
}
if ($Editor) {
    . "$PSScriptRoot/windows_assistant_editor.ps1"
    Test-AssistantEditor
    return
}
if ((Find-ModelWindow) -ne 0) {throw 'Settings already open'}
$listener=[Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
$listener.Start()
$address="http://127.0.0.1:$($listener.LocalEndpoint.Port)/v1"
$launch=[Diagnostics.ProcessStartInfo]::new($image,'--settings')
$launch.WorkingDirectory=$stage
$launch.UseShellExecute=$false
$launch.Environment['ZAPIME_TEST_LIBRARY_ID']=$label
$proc=$null
try {
    $proc=[Diagnostics.Process]::Start($launch)
    Wait-ModelWindow { (Find-ModelWindow) -ne 0 } 'open manager'
    $window=Find-ModelWindow
    $ownerId=0
    [void][ModelWindow]::GetWindowThreadProcessId($window,[ref]$ownerId)
    if ($ownerId -ne $proc.Id) {throw 'Unexpected manager owner'}
    Wait-ModelWindow { [ModelWindow]::GetProp($window,'ZapIME.FluentReady') -eq 301 } 'initial layout'
    $view=[Windows.Automation.AutomationElement]::FromHandle($window)
    Invoke-ModelButton 'zap545'
    Invoke-ModelButton 'ModelFirst'
    Invoke-ModelButton 'ModelLocal'
    Wait-ModelWindow { (Find-ModelElement 'ModelLocalAddress') -ne $null } 'local service form'
    Wait-ModelWindow { (Find-ModelElement 'ModelKey').Current.IsPassword } 'masked key'
    Set-ModelValue 'ModelName' 'Loopback'
    Set-ModelValue 'ModelLocalAddress' $address
    if ((Find-ModelElement 'ModelSave').Current.IsEnabled -or $listener.Pending()) {throw 'Premature test or save'}
    Invoke-ModelButton 'ModelTest'
    Send-ModelFixture 'GET /v1/models' '{"data":[{"id":"synthetic"},{"id":"other"}]}'
    Send-ModelFixture 'POST /v1/chat/completions' '{"choices":[{"message":{"role":"assistant","content":"OK"}}]}'
    Invoke-ModelButton 'ModelSave'
    Test-ModelOverview
    if (!(Test-Path -LiteralPath "$scope/windows/models.dat")) {throw 'Missing isolated encrypted channel'}
    Test-AssistantWindow
    Invoke-ModelButton 'zap301'
    Wait-ModelWindow { [ModelWindow]::GetProp($window,'ZapIME.FluentReady') -eq 301 } 'return to settings'
    Invoke-ModelButton 'zap545'
    Test-ModelOverview
    Invoke-ModelButton 'ModelRefresh'
    Send-ModelFixture 'GET /v1/models' '{"data":[{"id":"other"}]}'
    Wait-ModelSelection 0 'invalid default cleared'
    if ($listener.Pending()) {throw 'Unexpected inference on refresh'}
    if (!$proc.CloseMainWindow() -or !$proc.WaitForExit(7000) -or $proc.ExitCode -ne 0) {throw 'Manager shutdown'}
    Write-Output 'PASS W13.1 WinUI add, test, encrypted save, five tasks, reload, missing model and no automatic fallback'
} finally {
    $listener.Stop()
    if ($proc -and !$proc.HasExited) { [void]$proc.CloseMainWindow() }
}
