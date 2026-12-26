"""Brand the pinned user-mode USB descriptors without changing audio format or IDs."""
import sys
from pathlib import Path
root = Path(sys.argv[1])
path = root / "descriptors.go"
source = path.read_text(encoding="utf-8")
def replace(old, new):
    global source
    if source.count(old) != 1:
        raise RuntimeError("Unexpected pinned descriptor source: " + old[:100])
    source = source.replace(old, new, 1)
replace('product := fmt.Sprintf("Virtual Cable %02d", cableNumber)', '''product := fmt.Sprintf("Virtual Cable %02d", cableNumber)
    playbackName, captureName := "", ""
    switch cableNumber {
    case 1:
        product = "PowerMix Headphones"
        playbackName, captureName = "PowerMix Headphones", "PowerMix Internal Game Capture"
    case 2:
        product = "PowerMix Microphone"
        playbackName, captureName = "PowerMix Internal Mic Feed", "PowerMix Microphone"
    }''')
replace('d.Strings[3] = stringDescriptor(serial)', '''d.Strings[3] = stringDescriptor(serial)
    if playbackName != "" {
        d.Strings[4] = stringDescriptor(playbackName)
        d.Strings[5] = stringDescriptor(captureName)
        // Set only iTerminal on the physical speaker and microphone terminals.
        // All audio topology, timing, IDs, serials and packet sizes are unchanged.
        for pos := 0; pos < len(d.Config); pos += int(d.Config[pos]) {
            n := int(d.Config[pos])
            if d.Config[pos+1] != DescriptorCSInterface { continue }
            if n == 9 && d.Config[pos+2] == 0x03 && d.Config[pos+3] == 3 { d.Config[pos+8] = 4 }
            if n == 12 && d.Config[pos+2] == 0x02 && d.Config[pos+3] == 4 { d.Config[pos+11] = 5 }
        }
    }''')
path.write_text(source, encoding="utf-8")
(root / "powermix_names_test.go").write_text('''package uac1
import (
    "encoding/binary"
    "testing"
    "unicode/utf16"
)
func readName(d []byte) string {
    var s []uint16
    for i := 2; i+1 < len(d); i += 2 { s = append(s, binary.LittleEndian.Uint16(d[i:i+2])) }
    return string(utf16.Decode(s))
}
func TestPowerMixDescriptorNames(t *testing.T) {
    for _, tc := range []struct{n int; product, playback, capture string}{
        {1,"PowerMix Headphones","PowerMix Headphones","PowerMix Internal Game Capture"},
        {2,"PowerMix Microphone","PowerMix Internal Mic Feed","PowerMix Microphone"},
    } {
        d, err := NewDescriptors(tc.n)
        if err != nil { t.Fatal(err) }
        if d.Product != tc.product || readName(d.Strings[2]) != tc.product || readName(d.Strings[4]) != tc.playback || readName(d.Strings[5]) != tc.capture { t.Fatal("name mismatch") }
        if binary.LittleEndian.Uint16(d.Device[10:12]) != uint16(0xCA00+tc.n) { t.Fatal("PID changed") }
        play, cap := false, false
        for pos := 0; pos < len(d.Config); pos += int(d.Config[pos]) {
            n := int(d.Config[pos])
            if d.Config[pos+1] != DescriptorCSInterface { continue }
            if n == 9 && d.Config[pos+2] == 3 && d.Config[pos+3] == 3 { play = d.Config[pos+8] == 4 }
            if n == 12 && d.Config[pos+2] == 2 && d.Config[pos+3] == 4 { cap = d.Config[pos+11] == 5 }
        }
        if !play || !cap { t.Fatal("physical terminal names missing") }
    }
}
''', encoding="utf-8")
