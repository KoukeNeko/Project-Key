# Types into a textarea in Microsoft Edge, a Chromium app that calls TSF's
# OnKeyDown/OnKeyUp without the test phase, and checks a lone Shift switches
# 中/英. Edge cannot be told to use one keyboard alone, so this makes Project
# Key the session's keyboard for the test and switches back to US English after.
# -Review exercises the Edge textarea. -WordReview adds a new, unsaved Word
# document. Both require a test profile with ZhuyinReconversion on. Neither
# switch changes the user's IME preferences.
param([switch]$Review, [switch]$WordReview)
$ErrorActionPreference = 'Stop'
if ($Review -or $WordReview) {
  $prefs = Get-ItemProperty 'HKCU:\Software\ProjectKey'
  if ($prefs.ZhuyinReconversion -ne 1) {
    throw 'Enable ZhuyinReconversion in the test profile first.'
  }
}
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing, System.Windows.Forms
Add-Type -Namespace PKB -Name Native -UsingNamespace System.Collections.Generic, System.Text -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, System.UIntPtr extra);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr hwnd);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint flags, int dx, int dy, uint data, System.UIntPtr extra);
delegate bool EnumProc(System.IntPtr hwnd, System.IntPtr lParam);
[DllImport("user32.dll")] static extern bool EnumWindows(EnumProc proc, System.IntPtr lParam);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(System.IntPtr hwnd, StringBuilder name, int size);
[DllImport("user32.dll")] static extern bool IsWindowVisible(System.IntPtr hwnd);
[DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(System.IntPtr hwnd, int attr, out int value, int size);
[DllImport("user32.dll")] static extern bool GetWindowRect(System.IntPtr hwnd, out RECT rect);
[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(System.IntPtr hwnd, out uint pid);
public struct RECT { public int Left, Top, Right, Bottom; }
// "left,top,right,bottom" of every visible 中／英 badge window.
public static List<string> VisibleWindows(string windowClass) {
  var found = new List<string>();
  EnumWindows((hwnd, _) => {
    var name = new StringBuilder(64);
    GetClassName(hwnd, name, 64);
    if (name.ToString() != windowClass || !IsWindowVisible(hwnd)) return true;
    // CandidateWindow::finishHide cloaks the window without clearing WS_VISIBLE.
    int cloaked;
    if (DwmGetWindowAttribute(hwnd, 14 /* DWMWA_CLOAKED */, out cloaked, sizeof(int)) == 0 && cloaked != 0) return true;
    RECT r;
    if (GetWindowRect(hwnd, out r)) { uint pid; GetWindowThreadProcessId(hwnd, out pid); found.Add(r.Left + "," + r.Top + "," + r.Right + "," + r.Bottom + ",pid " + pid); }
    return true;
  }, System.IntPtr.Zero);
  return found;
}
'@
[void][PKB.Native]::SetProcessDPIAware()
$edge = "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe"
$profile = Join-Path $env:TEMP "ProjectKey-edge-$PID"
$page = Join-Path $env:TEMP "ProjectKey-edge-$PID.html"
Set-Content $page '<!doctype html><meta charset="utf-8"><title>Project Key browser test</title><textarea id="t" style="width:600px;height:200px;font-size:20px" autofocus></textarea>
<textarea id="mirror" aria-label="Review mirror"></textarea>
<script>
const source = document.querySelector("#t"), mirror = document.querySelector("#mirror");
source.addEventListener("input", () => mirror.value = source.value);
mirror.addEventListener("focus", () => mirror.setSelectionRange(mirror.value.length, mirror.value.length));
</script>' -Encoding utf8
$pwsh = (Get-Process -Id $PID).Path
$browser = Start-Process $edge -PassThru -ArgumentList "--user-data-dir=`"$profile`"", '--no-first-run', '--new-window', "file:///$($page.Replace('\', '/'))"
try {
  $A = [Windows.Automation.AutomationElement]
  $window = $null
  for ($i = 0; $i -lt 100 -and -not $window; $i++) {
    Start-Sleep -Milliseconds 200
    $window = $A::RootElement.FindFirst('Children', [Windows.Automation.PropertyCondition]::new($A::NameProperty, 'Project Key browser test - Profile 1 - Microsoft Edge'))
    if (-not $window) { $window = $A::RootElement.FindAll('Children', [Windows.Automation.Condition]::TrueCondition) | Where-Object { $_.Current.Name -like 'Project Key browser test*' } | Select-Object -First 1 }
  }
  if (-not $window) { throw 'Edge did not open the test page' }
  $hwnd = [IntPtr]$window.Current.NativeWindowHandle
  [PKB.Native]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [PKB.Native]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
  [void][PKB.Native]::SetForegroundWindow($hwnd)
  Start-Sleep -Milliseconds 500
  [PKB.Native]::keybd_event(0x1B, 0, 0, [UIntPtr]::Zero); [PKB.Native]::keybd_event(0x1B, 0, 2, [UIntPtr]::Zero)
  $area = $null
  # The page's textarea, not the address bar: the first edit inside the document.
  for ($i = 0; $i -lt 50 -and -not $area; $i++) {
    Start-Sleep -Milliseconds 200
    $document = $window.FindFirst('Descendants', [Windows.Automation.PropertyCondition]::new($A::ControlTypeProperty, [Windows.Automation.ControlType]::Document))
    if ($document) { $area = $document.FindFirst('Descendants', [Windows.Automation.PropertyCondition]::new($A::ControlTypeProperty, [Windows.Automation.ControlType]::Edit)) }
  }
  if (-not $area) { throw 'no textarea' }
  # A real click, as a user does: Chromium learns the caret position from it.
  $box = $area.Current.BoundingRectangle
  [void][PKB.Native]::SetCursorPos([int]($box.Left + 40), [int]($box.Top + 20))
  [PKB.Native]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); [PKB.Native]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 300
  & $pwsh -NoProfile -STA -Command @'
Add-Type @"
using System; using System.Runtime.InteropServices;
namespace PKS { [ComImport, Guid("71c6e74c-0f28-11d8-a82a-00065b84435c"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface M { [PreserveSig] int ActivateProfile(uint t, ushort l, ref Guid c, ref Guid p, IntPtr h, uint f); }
public static class S { public static int Run() { var m = (M)Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("33C53A50-F456-4884-B049-85FD643ECFED")));
Guid c = new Guid("A11BBC41-85CF-449F-96B0-F1C5DBDB2213"), p = new Guid("570A6239-8C24-43D1-A2E9-C7C45C7512DA");
return m.ActivateProfile(1, 0x0404, ref c, ref p, IntPtr.Zero, 0x20000000 | 0x4); } } }
"@
exit [PKS.S]::Run()
'@
  Start-Sleep -Milliseconds 800

  function Press([byte]$vk) { [PKB.Native]::keybd_event($vk, 0, 0, [UIntPtr]::Zero); [PKB.Native]::keybd_event($vk, 0, 2, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60 }
  function Tap-Shift { [PKB.Native]::keybd_event(0x10, 0, 0, [UIntPtr]::Zero); [PKB.Native]::keybd_event(0x10, 0, 2, [UIntPtr]::Zero); Start-Sleep -Milliseconds 200 }
  function Value { Start-Sleep -Milliseconds 300; $area.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value }

  Press 0x4A; Press 0x49; Press 0x33; Press 0x0D   # ji3 Enter
  "after ji3 Enter: [$(Value)]"
  Tap-Shift
  # The 中／英 badge: a visible window of its class, under the textarea's caret.
  Start-Sleep -Milliseconds 150
  $badges = [PKB.Native]::VisibleWindows('ProjectKeyModeBadge')
  "badges: $($badges -join '; ')"
  $screen = [Windows.Forms.Screen]::PrimaryScreen.Bounds
  $shot = [Drawing.Bitmap]::new($screen.Width, $screen.Height)
  [Drawing.Graphics]::FromImage($shot).CopyFromScreen(0, 0, 0, 0, $shot.Size)
  $shot.Save((Join-Path $PSScriptRoot '..\build\shots\browser-badge.png'))
  $areaRect = $area.Current.BoundingRectangle
  if (-not $badges) { throw 'no 中／英 badge after Shift' }
  $top = [int]($badges[0] -split ',')[1]
  if ($top -lt $areaRect.Top -or $top -gt $areaRect.Bottom) { throw "the badge is not by the textarea ($($areaRect)): $($badges[0])" }
  Press 0x4F; Press 0x4B                          # ok
  Tap-Shift
  Press 0x52; Press 0x55; Press 0x50; Press 0x20; Press 0x0D   # rup Space Enter
  $text = Value
  "after Shift ok Shift rup: [$text]"
  if ($text -ne '我ok今') { throw "expected 我ok今, got [$text]" }
  function Test-Reconversion([IntPtr]$target, [scriptblock]$readText, $mirrorField = $null) {
    function Check-Focus {
      if ([PKB.Native]::GetForegroundWindow() -ne $target) { throw 'Test window lost focus' }
    }
    function Reopen-Word {
      Check-Focus
      [PKB.Native]::keybd_event(0x10, 0, 0, [UIntPtr]::Zero)
      try { Press 0x08 } finally { [PKB.Native]::keybd_event(0x10, 0, 2, [UIntPtr]::Zero) }
      Start-Sleep -Milliseconds 150
    }
    $prefix = & $readText
    foreach ($cancel in @($true, $false)) {
      foreach ($key in @(0x54, 0xBF, 0x36, 0x47, 0x34, 0x0D)) { Check-Focus; Press $key } # t/6g4
      $before = & $readText
      if ($before -notin @("${prefix}城市", "${prefix}程式")) { throw "Unexpected commit [$before]" }
      if ([PKB.Native]::VisibleWindows('IME_Candidate_Window').Count) { throw 'Candidate panel already visible before review' }
      Reopen-Word
      if (-not [PKB.Native]::VisibleWindows('IME_Candidate_Window').Count) { throw 'Review panel did not open' }
      if ((& $readText) -ne $before) { throw 'Preview edited the document' }
      Check-Focus
      if ($cancel) { Press 0x1B } else { Press 0x31 }
      $after = & $readText
      if ([PKB.Native]::VisibleWindows('IME_Candidate_Window').Count) { throw 'Review panel did not close' }
      $expected = if ($cancel) { $before } elseif ($before.EndsWith('城市')) { "${prefix}程式" } else { "${prefix}城市" }
      if ($after -ne $expected) { throw "Expected [$expected], got [$after]" }
      $prefix = $after
    }
    if ($mirrorField) {
      # Chromium must keep the last word when a review edits the middle occurrence.
      foreach ($confirm in @(0x1B, 0x0D, 0x31)) {
        foreach ($key in (@(0x54, 0xBF, 0x36, 0x47, 0x34) * 3 + @(0x0D))) { Check-Focus; Press $key }
        $before = & $readText
        if (-not $before.StartsWith($prefix) -or $before.Substring($prefix.Length) -notmatch '^(城市|程式){3}$') {
          throw "Unexpected three-word commit [$before]"
        }
        Reopen-Word
        [PKB.Native]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero)
        try { Press 0x25 } finally { [PKB.Native]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero) }
        if ((& $readText) -ne $before -or -not [PKB.Native]::VisibleWindows('IME_Candidate_Window').Count) {
          throw 'Ctrl+Left lost the review or edited the document'
        }
        $middle = $prefix.Length + 2
        $word = if ($before.Substring($middle, 2) -eq '城市') { '程式' } else { '城市' }
        $expected = if ($confirm -eq 0x1B) { $before } else { $before.Remove($middle, 2).Insert($middle, $word) }
        Check-Focus
        Press $confirm
        $after = & $readText
        if ($after -ne $expected) { throw "Middle word review expected [$expected], got [$after]" }
        if ([PKB.Native]::VisibleWindows('IME_Candidate_Window').Count) { throw 'Review panel stayed open' }
        $prefix = $after
      }
      # Move focus without sending Tab or arrow keys that would invalidate the snapshot themselves.
      foreach ($key in @(0x54, 0xBF, 0x36, 0x47, 0x34, 0x0D)) { Check-Focus; Press $key }
      $original = & $readText
      if ($original -eq $prefix) { throw 'No new commit for the focus test' }
      $mirrorField.SetFocus()
      Start-Sleep -Milliseconds 300
      if (-not $mirrorField.Current.HasKeyboardFocus -or
          $mirrorField.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -ne $original) {
        throw 'Second field must be focused and contain identical text'
      }
      Reopen-Word
      if ([PKB.Native]::VisibleWindows('IME_Candidate_Window').Count -or (& $readText) -ne $original) {
        throw 'Review crossed the editor boundary'
      }
    }
  }
  if ($Review -or $WordReview) {
    $mirrorField = $document.FindFirst('Descendants', [Windows.Automation.PropertyCondition]::new($A::NameProperty, 'Review mirror'))
    if (-not $mirrorField) { throw 'Missing second textarea' }
    Test-Reconversion $hwnd { Value } $mirrorField
    'Edge reconversion passed'
  }
  if ($WordReview) {
    $word = New-Object -ComObject Word.Application
    $doc = $null
    try {
      $doc = $word.Documents.Add()
      $word.Visible = $true
      $word.Activate()
      $doc.Activate()
      $wordWindow = [IntPtr]$doc.ActiveWindow.Hwnd
      [void][PKB.Native]::SetForegroundWindow($wordWindow)
      $word.Selection.TypeText("😀GitHub ")
      $doc.Range(2, 8).Font.Bold = -1
      Start-Sleep -Milliseconds 800
      Test-Reconversion $wordWindow { Start-Sleep -Milliseconds 300; $doc.Content.Text.TrimEnd([char]13) }
      if ($doc.Range(2, 8).Font.Bold -ne -1) { throw 'Formatting changed before the corrected word' }
      'Word reconversion passed'
    } finally {
      if ($doc) { $doc.Close(0) }
      if ($word.Documents.Count -eq 0) { $word.Quit(0) }
    }
  }
  'BrowserTest passed'
} finally {
  & $pwsh -NoProfile -STA -File (Join-Path $PSScriptRoot 'RestoreKeyboard.ps1') | Out-Null
  Stop-Process -Id $browser.Id -ErrorAction SilentlyContinue
  Get-Process msedge -ErrorAction SilentlyContinue | Where-Object { $_.Path -and (Get-CimInstance Win32_Process -Filter "ProcessId=$($_.Id)").CommandLine -like "*$profile*" } | Stop-Process -Force
}
