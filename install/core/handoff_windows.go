//go:build windows

package main

// handoff: Windows asks its firewall per program, once; the installed copy is the one the installer runs
func handoff(args []string) {}
