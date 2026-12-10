package ai

import "sort"

// lateCancelTargets returns CancelEntryStart (late gatling) targets in a
// stable order; exported as the M-row "late:" tag.
func lateCancelTargets(late map[string]int) []string {
	if len(late) == 0 {
		return nil
	}
	out := make([]string, 0, len(late))
	for t := range late {
		out = append(out, t)
	}
	sort.Strings(out)
	return out
}

// lateCancel describes a CancelEntryStart (late gatling) edge.
type lateCancel struct {
	Frame    int  // sprite frames elapsed before the entry opens (entry frame = Frame+1)
	Buffered bool // CancelBufferStart also lists the target: an early press fires on the entry frame
}

// lateCancelOf reports m's late entry into tok (or its base token), but
// only when tok is reachable solely through that entry; a regular
// hit/block cancel into the same target keeps its normal timing.
func lateCancelOf(m *GameMove, tok, baseTok string) (lateCancel, bool) {
	if m == nil || len(m.LateCancels) == 0 {
		return lateCancel{}, false
	}
	for _, t := range []string{tok, baseTok} {
		if listContains(m.HitOrBlockCancels, t) || listContains(m.HitCancels, t) {
			return lateCancel{}, false
		}
	}
	for _, t := range []string{tok, baseTok} {
		if f, ok := m.LateCancels[t]; ok {
			return lateCancel{Frame: f, Buffered: m.LateBuffered[t]}, true
		}
	}
	return lateCancel{}, false
}

// lateStunNeed is the stun a late gatling must fit: the move hits on frame
// startup+1 and the entry opens on frame Frame+1, so the follow-up connects
// (Frame - startup) + nextStartup frames after the hit. A buffered entry
// fires exactly on the entry frame (no execution margin); an unbuffered one
// keeps the normal margin for a manual press.
func lateStunNeed(lc lateCancel, curStartup, nextStartup, margin int) (delay, need int) {
	delay = max(0, lc.Frame-curStartup)
	if lc.Buffered {
		margin = 0
	}
	return delay, delay + nextStartup + margin
}

// lateMinFrame is the loader's earliest press frame for a late gatling:
// two frames before the entry when buffered (mirroring the startup-1
// convention of regular cancels), otherwise the entry frame itself.
func lateMinFrame(lc lateCancel) int {
	if lc.Buffered {
		return max(1, lc.Frame-1)
	}
	return lc.Frame + 1
}
