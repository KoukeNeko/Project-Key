// SPDX-License-Identifier: AGPL-3.0-only
// Built into 0c's Go module (AGPL-3.0), so this file is under 0c's licence, not Project Key's.
package main

import (
	"os"
	"unsafe"

	"golang.org/x/sys/windows"
)

// raisePriority puts this process and all its descendants (the venv python.exe launcher and the interpreter it starts)
// in the above-normal priority class, so the neural worker meets 0c's 100 ms deadline on a machine busy with other
// jobs. It changes only scheduling, never what is computed. Returns how many processes were changed.
func raisePriority() int {
	snap, err := windows.CreateToolhelp32Snapshot(windows.TH32CS_SNAPPROCESS, 0)
	if err != nil {
		return 0
	}
	defer windows.CloseHandle(snap)
	children := map[uint32][]uint32{}
	var e windows.ProcessEntry32
	e.Size = uint32(unsafe.Sizeof(e))
	for err = windows.Process32First(snap, &e); err == nil; err = windows.Process32Next(snap, &e) {
		children[e.ParentProcessID] = append(children[e.ParentProcessID], e.ProcessID)
	}
	n := 0
	for queue := []uint32{uint32(os.Getpid())}; len(queue) > 0; queue = queue[1:] {
		pid := queue[0]
		if h, err := windows.OpenProcess(windows.PROCESS_SET_INFORMATION, false, pid); err == nil {
			if windows.SetPriorityClass(h, windows.ABOVE_NORMAL_PRIORITY_CLASS) == nil {
				n++
			}
			windows.CloseHandle(h)
		}
		queue = append(queue, children[pid]...)
	}
	return n
}
