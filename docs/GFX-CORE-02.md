# GFX-CORE-02 — render-target ownership and UI composition

## Starting checkpoint

The local GRD-02R1 checkpoint records the source used for the verified
23-file `runtime-final` development stage. The original 85,550-event,
19-marker campaign recording and all prior runtime stages remain private
and unchanged. See [GRD-02](GRD-02.md) for the full replay, allocator
measurements and opt-in flight steering validation.

This is a development checkpoint, not Alpha 3 acceptance. The maintainer
confirmed the First Flight radar improvement, but Escape had not reached
its radar-visible checkpoint; active lock and physical device-specific
flight steering remain unverified. The original renderer freeze did not
recur in the full raw replay, which does not prove the original device
failure was eliminated. Menu overprinting and other composition issues
remain open at the checkpoint.
