//go:build windows

package main

import "time"

// discover: Windows 10 and later resolve .local names but have no Bonjour browser without extra software (Bonjour
// for Windows' dns-sd, or the DnsServiceBrowse API, see install/windows/README.md). Until then the user types the
// MPC's address (Preferences > Network on the MPC); it is remembered.
func discover(timeout time.Duration) []Candidate { return nil }

func resolveHost(host string, timeout time.Duration) string { return "" }
