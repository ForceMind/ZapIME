# SPDX-License-Identifier: GPL-3.0-only
# Dot-sourced only from the guarded Windows model fixture. The caller owns
# a fresh process-local TSF profile, a RichEdit and a random isolated scope.
function Test-AssistantEditor {
    if ($env:GITHUB_ACTIONS -cne 'true' -or $env:RUNNER_ENVIRONMENT -cne 'github-hosted' -or
        $env:GITHUB_RUN_ID -cnotmatch '^[0-9]+$' -or $env:GITHUB_RUN_ATTEMPT -cnotmatch '^[0-9]+$' -or
        $env:ZAPIME_EMPTY_ZH_FIXTURE -cne $env:GITHUB_RUN_ID -or
        $env:ZAPIME_TEST_LIBRARY_ID -cnotmatch '^[a-f0-9]{32}$' -or
        $Owner -le 0 -or (Get-Process -Id $Owner).Path -ne (Join-Path $stage 'ZapIMEWindowsProfileProbe.exe')) {
        throw 'Dedicated assistant editor fixture required'
    }
    $windowOwner=$Owner
    if($Browser){
        [void][ModelWindow]::GetWindowThreadProcessId([IntPtr]$Frame,[ref]$windowOwner)
        $chrome=Get-Process -Id $windowOwner
        if($chrome.Path -ne (Join-Path $env:ProgramFiles 'Google/Chrome/Application/chrome.exe') -or
           $chrome.MainWindowHandle.ToInt64() -ne $Frame -or !$chrome.MainWindowTitle.StartsWith('ZapIME-selected')){
            throw 'Expected only the synthetic Chrome editor'
        }
    }
    foreach($handle in $Frame,$Sink,$Editor) {
        $actual=0
        [void][ModelWindow]::GetWindowThreadProcessId([IntPtr]$handle,[ref]$actual)
        if($actual -ne $windowOwner){throw 'Unexpected editor process'}
    }
    if([ModelWindow]::GetProp([IntPtr]$Frame,'ZapIME.Test.RestoreFocus').ToInt64() -ne $Editor -or
       [ModelWindow]::GetProp([IntPtr]$Sink,'ZapIME.QuickEndpoint.1') -eq 0){throw 'Unmarked editor'}
    Add-Type -AssemblyName System.Security.Cryptography.ProtectedData
    $directory=Join-Path $env:LOCALAPPDATA "ZapIME/isolated/$($env:ZAPIME_TEST_LIBRARY_ID)/windows"
    $file=Join-Path $directory 'models.dat'
    $listener=[Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
    $listener.Start()
    $created=$false
    try {
        $id=[guid]::NewGuid()
        $book=@{Revision=[guid]::NewGuid();Active=$id;Channels=@(@{
            Id=$id;Name='Synthetic';Local=$true;Address="http://127.0.0.1:$($listener.LocalEndpoint.Port)/v1"
            SealedKey='';Models=@('synthetic');Default='synthetic';Overrides=@($null,$null,$null,$null,$null)
        })}
        $bytes=[Text.Encoding]::UTF8.GetBytes(($book|ConvertTo-Json -Compress -Depth 6))
        $salt=[Text.Encoding]::UTF8.GetBytes('ZapIME.Windows.ModelCatalog.v1')
        $protected=[Security.Cryptography.ProtectedData]::Protect($bytes,$salt,[Security.Cryptography.DataProtectionScope]::CurrentUser)
        [void][IO.Directory]::CreateDirectory($directory)
        $out=[IO.File]::Open($file,[IO.FileMode]::CreateNew)
        $created=$true
        try { $out.Write($protected,0,$protected.Length) } finally { $out.Dispose() }
        $modes=if($Browser){'after'}else{'moved','after','here'}
        foreach($mode in $modes) {
            Write-Output "W13.2 testing browser=$Browser mode=$mode"
            if([ModelWindow]::GetForegroundWindow().ToInt64() -ne $Frame){throw 'Fixture lost foreground'}
            $selected=$mode -ne 'here'
            $end=if($selected){7}else{1}
            if(!$Browser){[void][ModelWindow]::SendMessageW([IntPtr]$Editor,0xB1,1,$end)}
            Start-Sleep -Milliseconds 90
            $stamp=[ModelWindow]::SendMessageW([IntPtr]$Sink,$CaptureMessage,[IntPtr]$Editor,0).ToInt64()
            if($stamp -le 1 -or [bool]($stamp -band 1) -ne $selected){throw "Unexpected TSF capture $stamp"}
            $launch=[Diagnostics.ProcessStartInfo]::new($image,"--assistant $Frame $Editor $stamp")
            $launch.WorkingDirectory=$stage
            $launch.UseShellExecute=$false
            $proc=[Diagnostics.Process]::Start($launch)
            try {
                [void][ModelWindow]::AllowSetForegroundWindow($proc.Id)
                Wait-ModelWindow { [ModelWindow]::FindWindow('ZapIME.Assistant','闪电助手') -ne 0 } 'assistant window'
                $h=[ModelWindow]::FindWindow('ZapIME.Assistant','闪电助手')
                $actual=0
                [void][ModelWindow]::GetWindowThreadProcessId($h,[ref]$actual)
                if($proc.Id -ne $actual){throw 'Assistant window belonged to another process'}
                $view=[Windows.Automation.AutomationElement]::FromHandle($h)
                Wait-ModelWindow { [ModelWindow]::GetForegroundWindow() -eq $h -and (Find-ModelElement 'ChatQuestion') } 'active question'
                Set-ModelValue 'ChatQuestion' 'synthetic question'
                Wait-ModelWindow { (Find-ModelElement 'ChatSend').Current.IsEnabled } 'local channel'
                if($listener.Pending() -or (Find-ModelElement 'ChatRemove') -or
                    [bool](Find-ModelElement 'ChatAttach') -ne $selected){throw 'Unexpected initial state'}
                $want='synthetic question'
                if($selected){
                    Invoke-ModelButton 'ChatAttach'
                    Wait-ModelWindow { (Find-ModelElement 'ChatRemove') -ne $null } 'selection preview'
                    Wait-ModelWindow { [ModelWindow]::GetForegroundWindow() -eq $h } 'assistant foreground after preview'
                    if($mode -eq 'moved'){
                        Invoke-ModelButton 'ChatRemove'
                        Wait-ModelWindow { (Find-ModelElement 'ChatAttach') -ne $null } 'removed selection'
                    }else{
                        $want+="`n`n选中文字：`nSOURCE"
                    }
                }
                if($listener.Pending()){throw 'Request sent before review'}
                Invoke-ModelButton 'ChatSend'
                $chunk="data: {""choices"":[{""delta"":{""content"":""$mode""},""finish_reason"":""stop""}]}`r`n`r`ndata: [DONE]`r`n`r`n"
                Send-ModelFixture 'POST /v1/chat/completions' $chunk -Conversation -Expected $want
                Wait-ModelWindow { (Find-ModelElement 'ChatInsert').Current.IsEnabled } 'insert available'
                if($mode -eq 'moved'){
                    [void][ModelWindow]::SendMessageW([IntPtr]$Editor,0xB1,0,0)
                    Start-Sleep -Milliseconds 80
                }
                Invoke-ModelButton 'ChatInsert'
                if($mode -eq 'moved'){
                    Wait-ModelWindow {
                        $b=Find-ModelElement 'ChatInsert'
                        $b -and !$b.Current.IsEnabled -and (Find-ModelElement 'ChatCopy').Current.IsEnabled
                    } 'moved selection rejected'
                    Invoke-ModelButton 'ChatClose'
                }
                if(!$proc.WaitForExit(5200)){
                    $phase=[ModelWindow]::GetProp($h,'ZapIME.AssistantPhase').ToInt64()
                    $editPhase=[ModelWindow]::GetProp([IntPtr]$Sink,'ZapIME.Stage').ToInt64()
                    $active=[ModelWindow]::GetForegroundWindow() -eq $h
                    $repeat=$listener.Pending()
                    throw "Assistant exit timeout in $mode, phase=$phase edit=$editPhase active=$active repeat=$repeat"
                }
                if($proc.ExitCode -ne 0){throw "Assistant exit code $($proc.ExitCode) in $mode"}
                if($listener.Pending()){throw "Assistant request replay in $mode"}
            } catch {
                $editPhase=[ModelWindow]::GetProp([IntPtr]$Sink,'ZapIME.Stage').ToInt64()
                Write-Output "W13.2 stopped in $mode, editor stage $editPhase"
                if($Browser -and $h){
                    $chrome.Refresh()
                    $hostPhase=[ModelWindow]::GetProp($h,'ZapIME.AssistantPhase').ToInt64()
                    Write-Output "W13.2 browser host stage $hostPhase, original selection=$($chrome.MainWindowTitle.StartsWith('ZapIME-selected'))"
                }
                throw
            } finally {
                if(!$proc.HasExited){
                    [void]$proc.CloseMainWindow()
                    if(!$proc.WaitForExit(1000)){$proc.Kill();[void]$proc.WaitForExit(2000)}
                }
                $proc.Dispose()
            }
        }
    } finally {
        $listener.Stop()
        if($created){[IO.File]::Delete($file)}
    }
}
