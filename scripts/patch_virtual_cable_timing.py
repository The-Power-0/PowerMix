#!/usr/bin/env python3
"""Patch the pinned BSD-licensed Virtual Cables transport, never the vendor driver."""
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
path = root / "server.go"
source = path.read_text(encoding="utf-8")

def replace(old, new):
    global source
    if source.count(old) != 1:
        raise SystemExit("Unexpected pinned companion source: " + old.splitlines()[0])
    source = source.replace(old, new, 1)

replace(
    "\tif base.Before(now) {\n\t\tbase = now\n\t}",
    """\t// Keep the endpoint's clock anchored across ordinary host/OS jitter.
\t// Reset only after a real idle/stall, bounding catch-up to 30 ms.
\t// Re-anchoring for every slightly late submit compounds that lateness
\t// into a sample-clock error (e.g. 10 ms URBs at 11 ms cadence).
\tif base.IsZero() || base.Before(now.Add(-30*time.Millisecond)) {
\t\tbase = now
\t}""",
)
replace(
    "\tisoNext map[uint32]time.Time",
    "\tisoNext map[uint32]time.Time\n\tisoTail map[uint32]chan struct{}",
)
replace(
    "\t\tisoNext: make(map[uint32]time.Time),",
    "\t\tisoNext: make(map[uint32]time.Time),\n\t\tisoTail: make(map[uint32]chan struct{}),",
)
replace(
    "func (c *connectionState) writeSubmit(",
    """// Preserve submission order independently for each audio endpoint.
// The connection reader remains asynchronous, so control and unlink traffic
// cannot be blocked behind a scheduled isochronous completion.
func (c *connectionState) chainIso(endpoint uint32) (<-chan struct{}, chan struct{}) {
\tc.mu.Lock()
\tdefer c.mu.Unlock()
\tprevious := c.isoTail[endpoint]
\tdone := make(chan struct{})
\tc.isoTail[endpoint] = done
\treturn previous, done
}

func (c *connectionState) writeSubmit(""",
)
replace(
    "\t\t\tstate.addPending(basic.Sequence, requestCancel)\n\t\t\tstate.wg.Add(1)\n\t\t\tgo func(job parsedSubmit) {\n\t\t\t\tdefer state.wg.Done()",
    """\t\t\tstate.addPending(basic.Sequence, requestCancel)
\t\t\tprevious, done := state.chainIso(basic.Endpoint)
\t\t\tstate.wg.Add(1)
\t\t\tgo func(job parsedSubmit, previous <-chan struct{}, done chan struct{}) {
\t\t\t\tdefer state.wg.Done()
\t\t\t\tdefer close(done)""",
)
replace(
    "\t\t\t\tdefer state.removePending(job.req.Basic.Sequence)\n\t\t\t\tif err := s.processSubmit",
    """\t\t\t\tdefer state.removePending(job.req.Basic.Sequence)
\t\t\t\tif previous != nil {
\t\t\t\t\tselect {
\t\t\t\t\tcase <-previous:
\t\t\t\t\tcase <-urbCtx.Done():
\t\t\t\t\t}
\t\t\t\t}
\t\t\t\tif err := s.processSubmit""",
)
replace("\t\t\t}(submit)\n", "\t\t\t}(submit, previous, done)\n")
path.write_text(source, encoding="utf-8")
(root / "powermix_timing_test.go").write_text('''package usbip

import (
    "io"
    "testing"
    "time"
)

func TestPowerMixIsoClockDoesNotAccumulateJitter(t *testing.T) {
    state := newConnectionState(io.Discard)
    start := time.Unix(123, 0)
    deadline := state.reserveIsoCompletion(1, 10, start)
    for i := 1; i <= 10000; i++ {
        // Model the observed delayed submit: host 1 ms late after each
        // completion, but a virtual packet still represents exactly 10 ms.
        deadline = state.reserveIsoCompletion(1, 10, deadline.Add(time.Millisecond))
        want := start.Add(time.Duration(i+1)*10*time.Millisecond)
        if !deadline.Equal(want) {
            t.Fatalf("endpoint clock drift at request %d: got %v want %v", i, deadline, want)
        }
    }
    now := deadline.Add(time.Second)
    if got := state.reserveIsoCompletion(1, 10, now); !got.Equal(now.Add(10*time.Millisecond)) {
        t.Fatalf("long idle did not reset clock: %v", got)
    }
    if got := state.reserveIsoCompletion(2, 10, now); !got.Equal(now.Add(10*time.Millisecond)) {
        t.Fatalf("capture direction did not keep independent clock: %v", got)
    }
}

func TestPowerMixIsoOrderIsIndependentPerEndpoint(t *testing.T) {
    state := newConnectionState(io.Discard)
    p1, d1 := state.chainIso(1)
    p2, d2 := state.chainIso(1)
    p3, d3 := state.chainIso(2)
    if p1 != nil || p2 != d1 || p3 != nil {
        t.Fatal("isochronous requests did not chain in per-endpoint order")
    }
    select {
    case <-p2: t.Fatal("second playback request released before first")
    default:
    }
    close(d1)
    select {
    case <-p2:
    default: t.Fatal("second playback request did not release")
    }
    close(d2)
    close(d3)
}
''', encoding="utf-8")
print("PowerMix companion: bounded isochronous clock and per-endpoint ordering patched.")
