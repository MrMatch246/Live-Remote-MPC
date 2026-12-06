//go:build darwin

package main

import (
	"os"
	"path/filepath"
	"syscall"
)

// handoff: run the installed lrsetup in this process's place when this one is another copy (the app opened from its
// download or build folder). Returns only when there is nothing to hand off to.
func handoff(args []string) {
	cur, inst := runningApp(), installedApp()
	if cur == "" || inst == "" {
		return
	}
	if c, _ := filepath.EvalSymlinks(cur); c == inst {
		return
	}
	exe := filepath.Join(inst, "Contents", "MacOS", "lrsetup")
	syscall.Exec(exe, append([]string{exe}, args...), os.Environ())
}
