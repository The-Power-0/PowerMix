"""Patch pinned companion with a PowerMix-owned opt-in headless mode."""
import sys
from pathlib import Path

root = Path(sys.argv[1])
def patch(name, pairs):
    path = root / name
    source = path.read_text(encoding="utf-8")
    for old, new in pairs:
        if source.count(old) != 1:
            raise RuntimeError(f"{name}: expected one patch anchor: {old[:80]}")
        source = source.replace(old, new, 1)
    path.write_text(source, encoding="utf-8", newline="\n")

patch("main.go", [
    ('var version = "0.5.13"', 'var version = "0.5.13-powermix"\nvar managedMode bool'),
    ('flag.Parse()', 'managed := flag.Bool("managed", false, "PowerMix-owned headless mode; stdin EOF stops the server")\n\tmanagedBroker := flag.Bool("managed-broker", false, "internal managed broker")\n\tflag.Parse()\n\tmanagedMode = *managed || *managedBroker'),
    ('\t\t\tshowFatalDialog(message + "\\n\\nDiagnostic log:\\n" + logPath)', '\t\t\tif !managedMode { showFatalDialog(message + "\\n\\nDiagnostic log:\\n" + logPath) }'),
    ('*selfTest || *dump)', '*selfTest || *dump || *managed)'),
    ('if err := manager.Restart(*cables); err != nil {', '''if *managed && (*address != "127.0.0.1:3240" || *cables != 2 || *latencyMS != 20) {
        failAndExit(logger, logPath, "Invalid managed route", nil, true)
    }
    if err := manager.Restart(*cables); err != nil {
        if *managed { failAndExit(logger, logPath, "Managed server startup failed", err, true) }'''),
    ('runGUI(manager)', 'if *managed { runManaged(manager); return }\n\trunGUI(manager)'),
])
patch("broker_windows.go", [
    ('parameters := fmt.Sprintf("--attach-broker --broker-address %s --broker-token %s", listener.Addr().String(), token)', '''parameters := fmt.Sprintf("--attach-broker --broker-address %s --broker-token %s", listener.Addr().String(), token)
    if managedMode { parameters += " --managed-broker" }'''),
    ('defer conn.Close()\n\tif _, err := fmt.Fprintln(conn, token);', '''defer conn.Close()
    // Only the managed session owns this exact localhost USB/IP route.
    attached := false
    defer func() { if managedMode && attached { if exe := findUSBIPExecutable(); exe != "" { detachOwnUSBIPPorts(exe, logger) } } }()
    if _, err := fmt.Fprintln(conn, token);'''),
    ('if len(fields) == 1 && fields[0] == "QUIT" {\n\t\t\treturn nil', '''if len(fields) == 1 && fields[0] == "QUIT" {
            if managedMode && attached {
                if exe := findUSBIPExecutable(); exe != "" { detachOwnUSBIPPorts(exe, logger) }
                attached = false
                _, _ = fmt.Fprintln(conn, "OK")
            }
            return nil'''),
    ('if err := runAttachHelper(count, logger); err != nil {', '''if managedMode && count != 2 {
            _, _ = fmt.Fprintln(conn, "ERR managed count")
            continue
        }
        if managedMode { attached = true }
        if err := runAttachHelper(count, logger); err != nil {'''),
    ('\t\t_, _ = fmt.Fprintln(conn, "OK")', '''        if managedMode { brandManagedEndpoints(logger) }
        _, _ = fmt.Fprintln(conn, "OK")'''),
])
(root / "managed_windows.go").write_text(r'''//go:build windows

package main

import (
    "io"
    "log"
    "os"
    "os/exec"
    "path/filepath"
    "strings"
    "syscall"
    "time"
    "unsafe"
)

// No HWND or message loop: the parent owns a private inherited stdin pipe.
func runManaged(manager *appServer) {
    guiManager = manager
    cableCount = 2
    done := make(chan struct{})
    go func() { _, _ = io.Copy(io.Discard, os.Stdin); close(done) }()
    go startCableBroker()
    select {
    case <-done:
    case err := <-manager.done:
        if err != nil { manager.logger.Printf("Managed server stopped: %v", err) }
        manager.done = nil
    }
    stopCableBroker()
}

// Resolve the protected default install directory using Windows, not the
// caller's PATH or environment. Never run a sibling from a writable bundle.
func brandManagedEndpoints(logger *log.Logger) {
    id := windowsGUID{Data1: 0x905e63b6, Data2: 0xc1bf, Data3: 0x494e, Data4: [8]byte{0xb2,0x9c,0x65,0xb7,0x32,0xd3,0xd2,0x1a}}
    var p *uint16
    hr, _, _ := procSHGetKnownFolderPath.Call(uintptr(unsafe.Pointer(&id)), 0, 0, uintptr(unsafe.Pointer(&p)))
    if int32(hr) != 0 || p == nil { logger.Print("Branding: Program Files unavailable"); return }
    defer procCoTaskMemFree.Call(uintptr(unsafe.Pointer(p)))
    var wide []uint16
    for i := 0; i < 32768; i++ {
        c := *(*uint16)(unsafe.Add(unsafe.Pointer(p), i*2))
        if c == 0 { break }; wide = append(wide,c)
    }
    if len(wide)==0 || len(wide)==32768 { return }
    root := filepath.Join(syscall.UTF16ToString(wide),"PowerMix")
    exe, err := os.Executable()
    if err != nil || !strings.EqualFold(filepath.Clean(exe), filepath.Join(root,"virtual-cables","virtualcables.exe")) {
        logger.Print("Branding skipped outside the protected default PowerMix installation"); return
    }
    helper := filepath.Join(root,"PowerMix.exe")
    cmd := exec.Command(helper,"--brand-endpoints")
    cmd.Dir = root
    cmd.Stdout = logger.Writer()
    cmd.Stderr = logger.Writer()
    hideCommandWindow(cmd)
    // The helper has a bounded endpoint discovery loop. Do not block shutdown indefinitely.
    finished := make(chan error,1)
    if err := cmd.Start(); err != nil { logger.Printf("Branding launch failed: %v",err); return }
    go func(){ finished <- cmd.Wait() }()
    select {
    case err := <-finished:
        if err != nil { logger.Printf("Windows endpoint branding unavailable: %v",err) } else { logger.Print("PowerMix endpoint names verified") }
    case <-time.After(20*time.Second):
        _ = cmd.Process.Kill()
        logger.Print("Endpoint branding timed out")
    }
}
''', encoding="utf-8", newline="\n")
with (root / "gui_stub.go").open("a", encoding="utf-8") as stub:
    stub.write('\nfunc runManaged(manager *appServer) { manager.logger.Print("Managed mode is Windows-only") }\n')
