using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml.Controls.Primitives;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  private const int ModControl = 1;
  private const int ModAlt = 2;
  private const int ModShift = 4;
  private const int ModWin = 8;
  private const int DefaultDictationVk = 0xA5;
  private const int DefaultSimplifiedVk = 'F';
  private const int DefaultSimplifiedMods = ModControl | ModShift;
  private const int DefaultEmojiVk = 0xC0;
  private const int DefaultEmojiMods = ModShift;
  private const int DefaultOcrVk = 'O';
  private const int DefaultOcrMods = ModControl | ModShift;
  private const string RecordingKeyProp = "ProjectKeyRecordingKey";
  private delegate IntPtr HookProc(int code, IntPtr wParam, IntPtr lParam);
  private HookProc? keyHookProc;
  private IntPtr keyHook;
  private Action? stopRecording;

  private Action BindHotkey(ToggleButton button, string keyValue, string modsValue, int defaultVk, int defaultMods,
                            bool allowLoneModifier, Action? onChanged = null, bool allowGlobalKeys = false) {
    int modMask = allowGlobalKeys ? (ModControl | ModAlt | ModShift | ModWin) : (ModControl | ModAlt | ModShift);
    int savedVk = Read(keyValue, defaultVk);
    if (savedVk == 0) savedVk = defaultVk;
    int savedMods = Read(modsValue, defaultMods) & modMask;
    bool recording = false;
    bool updatingButton = false;
    IntPtr recordedHwnd = IntPtr.Zero;
    var heldModVks = new HashSet<int>();
    int pendingModifierVk = 0;
    Action? stopAction = null;

    void SetButton(bool isChecked, string text) {
      updatingButton = true;
      button.IsChecked = isChecked;
      button.Content = text;
      updatingButton = false;
    }

    void Unhook() {
      if (keyHook != IntPtr.Zero) {
        UnhookWindowsHookEx(keyHook);
        keyHook = IntPtr.Zero;
      }
      keyHookProc = null;
      if (recordedHwnd != IntPtr.Zero) {
        RemovePropW(recordedHwnd, RecordingKeyProp);
        recordedHwnd = IntPtr.Zero;
      }
      if (ReferenceEquals(stopRecording, stopAction)) stopRecording = null;
      recording = false;
      heldModVks.Clear();
      pendingModifierVk = 0;
    }

    void StopRecording() {
      if (!recording && keyHook == IntPtr.Zero) return;
      Unhook();
      SetButton(false, FormatHotkey(savedVk, savedMods));
    }
    stopAction = StopRecording;

    void FinishCapture(int vk, int mods) {
      Unhook();
      Write(keyValue, vk);
      Write(modsValue, mods);
      savedVk = vk;
      savedMods = mods;
      DispatcherQueue.TryEnqueue(() => {
        SetButton(false, FormatHotkey(savedVk, savedMods));
        onChanged?.Invoke();
      });
    }

    void CancelCapture() {
      Unhook();
      DispatcherQueue.TryEnqueue(() => SetButton(false, FormatHotkey(savedVk, savedMods)));
    }

    IntPtr HandleRecordedKey(int rawVk, uint scan, bool extended, bool up, bool repeat) {
      if (rawVk == 0xFF) return IntPtr.Zero;
      if (!allowGlobalKeys && rawVk is 0x5B or 0x5C) return IntPtr.Zero;  // let OS handle Win key

      int vk = ResolveRecordedVk(rawVk, scan, extended);
      bool isMod = (vk is >= 0xA0 and <= 0xA5) || (allowGlobalKeys && vk is 0x5B or 0x5C);

      if (!up) {
        if (repeat) return (IntPtr)1;
        if (isMod) {
          heldModVks.Add(vk);
          if (allowLoneModifier && heldModVks.Count == 1) {
            pendingModifierVk = vk;
            string preview = FormatKeyName(vk) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
          } else {
            pendingModifierVk = 0;
            string preview = FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
          }
          return (IntPtr)1;
        }
        pendingModifierVk = 0;
        int mods = (ModifiersFrom(heldModVks) | CurrentModifiers(allowGlobalKeys)) & modMask;
        if (vk == 0x1B && mods == 0) {
          CancelCapture();
          return (IntPtr)1;
        }
        if (IsAcceptableHotkey(vk, mods, allowLoneModifier, allowGlobalKeys)) {
          FinishCapture(vk, mods);
        } else {
          string msg = allowLoneModifier ? InterfaceLanguage.Text("請改用功能鍵、修飾鍵或組合鍵") : InterfaceLanguage.Text("請改用功能鍵或組合鍵");
          DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = msg; });
        }
        return (IntPtr)1;
      }

      if (isMod) {
        heldModVks.Remove(vk);
        if (allowLoneModifier && pendingModifierVk == vk && heldModVks.Count == 0) {
          FinishCapture(vk, 0);
        } else {
          string preview = heldModVks.Count > 0 ? FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…" : InterfaceLanguage.Text("請按壓組合鍵");
          DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
        }
        return (IntPtr)1;
      }
      return (IntPtr)1;
    }

    IntPtr OnRecordHook(int code, IntPtr wParam, IntPtr lParam) {
      if (code != 0) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);  // HC_ACTION = 0
      int rawVk = wParam.ToInt32();
      long lp = lParam.ToInt64();
      bool up = (lp & (1L << 31)) != 0;
      bool repeat = !up && (lp & (1L << 30)) != 0;
      bool extended = (lp & (1L << 24)) != 0;
      uint scan = (uint)((lp >> 16) & 0xFF);
      IntPtr handled = HandleRecordedKey(rawVk, scan, extended, up, repeat);
      return handled != IntPtr.Zero ? handled : CallNextHookEx(IntPtr.Zero, code, wParam, lParam);
    }

    IntPtr OnRecordLowLevelHook(int code, IntPtr wParam, IntPtr lParam) {
      if (code != 0 || recordedHwnd == IntPtr.Zero || GetForegroundWindow() != recordedHwnd) {
        return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);
      }
      int msg = wParam.ToInt32();
      bool down = msg is 0x0100 or 0x0104;  // WM_KEYDOWN, WM_SYSKEYDOWN
      bool up = msg is 0x0101 or 0x0105;    // WM_KEYUP, WM_SYSKEYUP
      if (!down && !up) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);
      var info = Marshal.PtrToStructure<KBDLLHOOKSTRUCT>(lParam);
      bool extended = (info.flags & 0x01) != 0;
      IntPtr handled = HandleRecordedKey((int)info.vkCode, info.scanCode, extended, up, repeat: false);
      return handled != IntPtr.Zero ? handled : CallNextHookEx(IntPtr.Zero, code, wParam, lParam);
    }

    SetButton(false, FormatHotkey(savedVk, savedMods));

    button.Checked += (_, _) => {
      if (updatingButton) return;
      stopRecording?.Invoke();
      recordedHwnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(AppWindow.Id);
      if (recordedHwnd != IntPtr.Zero) SetPropW(recordedHwnd, RecordingKeyProp, (IntPtr)1);
      heldModVks.Clear();
      pendingModifierVk = 0;
      recording = true;
      stopRecording = stopAction;
      if (allowGlobalKeys) {
        // Low-level hook runs before RegisterHotKey and Shell so Win, PrintScreen, and the current OCR key record cleanly.
        keyHookProc = OnRecordLowLevelHook;
        keyHook = SetWindowsHookExW(13, keyHookProc, GetModuleHandleW(null), 0);  // WH_KEYBOARD_LL = 13
      }
      if (keyHook == IntPtr.Zero) {
        keyHookProc = OnRecordHook;
        keyHook = SetWindowsHookExW(2, keyHookProc, IntPtr.Zero, GetCurrentThreadId());  // WH_KEYBOARD = 2
      }
      if (keyHook == IntPtr.Zero) {
        Unhook();
        SetButton(false, FormatHotkey(savedVk, savedMods));
        return;
      }
      button.Content = InterfaceLanguage.Text("請按壓組合鍵");
    };

    button.Unchecked += (_, _) => {
      if (updatingButton) return;
      StopRecording();
    };

    void ResetToDefault() {
      StopRecording();
      Write(keyValue, defaultVk);
      Write(modsValue, defaultMods);
      savedVk = defaultVk;
      savedMods = defaultMods;
      SetButton(false, FormatHotkey(savedVk, savedMods));
      onChanged?.Invoke();
    }

    showDefaults.Add(() => {
      StopRecording();
      savedVk = defaultVk;
      savedMods = defaultMods;
      SetButton(false, FormatHotkey(savedVk, savedMods));
      onChanged?.Invoke();
    });

    return ResetToDefault;
  }

  private static int ResolveRecordedVk(int vk, uint scan, bool extended) => vk switch {
    0x12 => extended ? 0xA5 : 0xA4,
    0x11 => extended ? 0xA3 : 0xA2,
    0x10 => MapVirtualKeyW(scan, 3) is uint mapped and (0xA0 or 0xA1) ? (int)mapped : (scan == 0x36 ? 0xA1 : 0xA0),
    _ => vk,
  };

  private static int ModifiersFrom(HashSet<int> heldModVks) {
    int mods = 0;
    if (heldModVks.Contains(0xA2) || heldModVks.Contains(0xA3)) mods |= ModControl;
    if (heldModVks.Contains(0xA4) || heldModVks.Contains(0xA5)) mods |= ModAlt;
    if (heldModVks.Contains(0xA0) || heldModVks.Contains(0xA1)) mods |= ModShift;
    if (heldModVks.Contains(0x5B) || heldModVks.Contains(0x5C)) mods |= ModWin;
    return mods;
  }

  private static int CurrentModifiers(bool includeWin = false) {
    int mods = 0;
    if ((GetKeyState(0x11) & 0x8000) != 0) mods |= ModControl;
    if ((GetKeyState(0x12) & 0x8000) != 0) mods |= ModAlt;
    if ((GetKeyState(0x10) & 0x8000) != 0) mods |= ModShift;
    if (includeWin && (((GetKeyState(0x5B) & 0x8000) != 0) || ((GetKeyState(0x5C) & 0x8000) != 0))) mods |= ModWin;
    return mods;
  }

  private static bool IsAcceptableHotkey(int vk, int mods, bool allowLoneModifier, bool allowGlobalKeys = false) {
    if (vk is 0x00 or 0x14 or 0xE7 or 0xFF) return false;  // 0x14: Caps Lock still locks, and may switch 中/英
    if (vk == 0x2C) return allowGlobalKeys;  // Print Screen allowed for global OCR hotkey
    if (vk is >= 0x10 and <= 0x12 or 0x5B or 0x5C or (>= 0xA0 and <= 0xA5)) return false;
    if (mods == ModAlt && vk is 0x73 or 0x09 or 0x1B) return false;  // Alt+F4, Alt+Tab, Alt+Esc
    if ((mods & (ModControl | ModAlt | (allowGlobalKeys ? ModWin : 0))) != 0) return true;
    if (!allowLoneModifier && mods == ModShift && vk is (>= 0xBA and <= 0xC0) or (>= 0xDB and <= 0xDF) or 0xE2) {
      // Classify the shifted character so German Shift+ß (?) is allowed while Shift+Ö/Ä/Ü stay rejected.
      char ch = ShiftedKeyChar(vk);
      if (ch == '\0' || !char.IsLetter(ch)) return true;
    }
    return vk is (>= 0x70 and <= 0x87) or 0x5D or 0x2D or 0x2E or 0x24 or 0x23 or 0x21 or 0x22 or 0x91 or 0x13 or 0x90
        or (>= 0xA6 and <= 0xB7);
  }

  private static char ShiftedKeyChar(int vk) {
    var state = new byte[256];
    state[0x10] = 0x80;  // VK_SHIFT
    var buf = new char[8];
    uint scan = MapVirtualKeyW((uint)vk, 0);
    int len = ToUnicodeEx((uint)vk, scan, state, buf, buf.Length, 4, GetKeyboardLayout(0));
    if (len != 0 && buf[0] != '\0') return buf[0];
    return (char)(MapVirtualKeyW((uint)vk, 2) & 0x7FFF);
  }

  private static string FormatModifiersPrefix(int mods) {
    var parts = new List<string>();
    if ((mods & ModControl) != 0) parts.Add("Ctrl");
    if ((mods & ModAlt) != 0) parts.Add("Alt");
    if ((mods & ModShift) != 0) parts.Add("Shift");
    if ((mods & ModWin) != 0) parts.Add("Win");
    return parts.Count > 0 ? string.Join("+", parts) + "+" : "";
  }

  private static string FormatHotkey(int vk, int mods) =>
      (vk == 0xC0 && mods == ModShift) ? "~" :
      (mods == 0 ? FormatKeyName(vk) : FormatModifiersPrefix(mods) + FormatKeyName(vk));

  private static string FormatKeyName(int vk) {
    switch (vk) {
      case 0xA5: return InterfaceLanguage.Text("右 ") + "Alt";
      case 0xA4: return InterfaceLanguage.Text("左 ") + "Alt";
      case 0x12: return "Alt";
      case 0xA3: return InterfaceLanguage.Text("右 ") + "Ctrl";
      case 0xA2: return InterfaceLanguage.Text("左 ") + "Ctrl";
      case 0x11: return "Ctrl";
      case 0xA1: return InterfaceLanguage.Text("右 ") + "Shift";
      case 0xA0: return InterfaceLanguage.Text("左 ") + "Shift";
      case 0x10: return "Shift";
      case 0x5D: return InterfaceLanguage.Text("選單鍵");
      case 0x2C: return "Print Screen";
      case 0x2D: return "Insert";
      case 0x2E: return "Delete";
      case 0x24: return "Home";
      case 0x23: return "End";
      case 0x21: return "Page Up";
      case 0x22: return "Page Down";
      case 0x91: return "Scroll Lock";
      case 0x13: return "Pause";
      case 0x14: return "Caps Lock";
      case 0x90: return "Num Lock";
      case 0x20: return "Space";
      case 0x09: return "Tab";
      case 0x0D: return "Enter";
      case 0x08: return "Backspace";
      case 0x1B: return "Esc";
      case 0x25: return "←";
      case 0x26: return "↑";
      case 0x27: return "→";
      case 0x28: return "↓";
      case >= 0x70 and <= 0x87: return $"F{vk - 0x6F}";
      case >= 0x30 and <= 0x39: return ((char)vk).ToString();
      case >= 0x41 and <= 0x5A: return ((char)vk).ToString();
      case >= 0x60 and <= 0x69: return $"Num {vk - 0x60}";
      case 0x6A: return "Num *";
      case 0x6B: return "Num +";
      case 0x6D: return "Num -";
      case 0x6E: return "Num .";
      case 0x6F: return "Num /";
      default: break;  // named by the keyboard layout
    }
    uint ch = MapVirtualKeyW((uint)vk, 2);  // MAPVK_VK_TO_CHAR
    char c = (char)(ch & 0x7FFF);
    if (ch > 0 && !char.IsControl(c) && !char.IsWhiteSpace(c)) return c.ToString();
    uint scan = MapVirtualKeyW((uint)vk, 0);
    if (scan != 0) {
      int lParam = (int)(scan << 16);
      if (vk is >= 0x21 and <= 0x2E or 0x5D or 0x6F or 0x90 or 0xA3 or 0xA5 or (>= 0xA6 and <= 0xB7)) lParam |= 1 << 24;
      var buf = new StringBuilder(64);
      if (GetKeyNameTextW(lParam, buf, buf.Capacity) > 0) return buf.ToString();
    }
    return $"0x{vk:X2}";
  }

  [StructLayout(LayoutKind.Sequential)]
  private record struct KBDLLHOOKSTRUCT {
    public uint vkCode;
    public uint scanCode;
    public uint flags;
    public uint time;
    public IntPtr dwExtraInfo;
  }

  [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
  private static extern IntPtr GetModuleHandleW(string? lpModuleName);

  [DllImport("user32.dll")]
  private static extern IntPtr GetForegroundWindow();

  [DllImport("user32.dll", SetLastError = true)]
  private static extern IntPtr SetWindowsHookExW(int idHook, HookProc lpfn, IntPtr hMod, uint dwThreadId);

  [DllImport("user32.dll", SetLastError = true)]
  private static extern bool UnhookWindowsHookEx(IntPtr hhk);

  [DllImport("user32.dll")]
  private static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);

  [DllImport("kernel32.dll")]
  private static extern uint GetCurrentThreadId();

  [DllImport("user32.dll")]
  private static extern short GetKeyState(int nVirtKey);

  [DllImport("user32.dll")]
  private static extern IntPtr GetKeyboardLayout(uint idThread);

  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  private static extern int ToUnicodeEx(
      uint wVirtKey, uint wScanCode, byte[] lpKeyState, [Out] char[] pwszBuff, int cchBuff, uint wFlags, IntPtr dwhkl);

  [DllImport("user32.dll")]
  private static extern uint MapVirtualKeyW(uint uCode, uint uMapType);

  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  private static extern int GetKeyNameTextW(int lParam, StringBuilder lpString, int cchSize);

  [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
  private static extern bool SetPropW(IntPtr hWnd, string lpString, IntPtr hData);

  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  private static extern IntPtr RemovePropW(IntPtr hWnd, string lpString);
}
