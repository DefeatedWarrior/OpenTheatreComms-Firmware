package protocol

import "math/bits"

// Layout is the slot plan carried in every beacon. Times are microseconds, each a multiple
// of 20 and at most 5100.
//
//	beacon | join | uplink 0..n-1 | mix gap | downlink 0..n-1 | (idle to 20 ms)
type Layout struct {
	BeaconUS, JoinUS, UpUS, GapUS, DownUS uint16
	NSlots                                uint8
}

const (
	LayoutUnitUS     = 20
	layoutFieldMaxUS = 255 * LayoutUnitUS
)

func fieldOK(us uint16) bool {
	return us != 0 && us <= layoutFieldMaxUS && us%LayoutUnitUS == 0
}

func (l Layout) fixedUS() uint32 { return uint32(l.BeaconUS) + uint32(l.JoinUS) + uint32(l.GapUS) }
func (l Layout) pairUS() uint32  { return uint32(l.UpUS) + uint32(l.DownUS) }

// TotalUS is the time used by all slots.
func (l Layout) TotalUS() uint32 { return l.fixedUS() + uint32(l.NSlots)*l.pairUS() }

// Valid reports whether every field is in range and the plan fits in one frame.
func (l Layout) Valid() bool {
	return l.NSlots >= 1 && l.NSlots <= MaxSlots && fieldOK(l.BeaconUS) && fieldOK(l.JoinUS) &&
		fieldOK(l.UpUS) && fieldOK(l.GapUS) && fieldOK(l.DownUS) && l.TotalUS() <= FrameUS
}

// JoinStartUS, UpStartUS, GapStartUS and DownStartUS are slot start times from the start of
// the frame.
func (l Layout) JoinStartUS() uint32 { return uint32(l.BeaconUS) }

func (l Layout) UpStartUS(slot uint8) uint32 {
	return uint32(l.BeaconUS) + uint32(l.JoinUS) + uint32(slot)*uint32(l.UpUS)
}

func (l Layout) GapStartUS() uint32 { return l.UpStartUS(l.NSlots) }

func (l Layout) DownStartUS(slot uint8) uint32 {
	return l.GapStartUS() + uint32(l.GapUS) + uint32(slot)*uint32(l.DownUS)
}

// MaxSlotPairs is the most slot pairs that fit in a frame with these slot times.
func (l Layout) MaxSlotPairs() uint8 {
	if l.pairUS() == 0 || l.fixedUS() >= FrameUS {
		return 0
	}
	n := (FrameUS - l.fixedUS()) / l.pairUS()
	if n > MaxSlots {
		n = MaxSlots
	}
	return uint8(n)
}

// HopMaxChannels is the most channels a hop sequence can use.
const HopMaxChannels = 16

// Band is a set of evenly spaced channels.
type Band struct {
	FirstHz, StepHz uint32
	Count           uint8
}

// DefaultBand is seven channels from 918.0 to 927.0 MHz.
var DefaultBand = Band{FirstHz: 918000000, StepHz: 1500000, Count: 7}

// FreqHz is the centre frequency of a channel, or 0 if it is out of range.
func (b Band) FreqHz(channel uint8) uint32 {
	if channel >= b.Count {
		return 0
	}
	return b.FirstHz + uint32(channel)*b.StepHz
}

func mix32(x uint32) uint32 {
	x ^= x >> 16
	x *= 0x7feb352d
	x ^= x >> 15
	x *= 0x846ca68b
	x ^= x >> 16
	return x
}

func shuffle(perm []uint8, seed, run uint32) {
	n := len(perm)
	for i := range perm {
		perm[i] = uint8(i)
	}
	state := mix32(seed ^ mix32(run+0x9e3779b9))
	for i := n - 1; i > 0; i-- {
		state = mix32(state + uint32(i))
		j := int(state % uint32(i+1))
		perm[i], perm[j] = perm[j], perm[i]
	}
}

// HopChannel is the channel index (0..n-1) for a frame: every device in a cell computes the
// same one from the cell's seed and the beacon's frame counter.
func HopChannel(seed, frame uint32, n uint8) uint8 {
	if n <= 1 {
		return 0
	}
	if n > HopMaxChannels {
		n = HopMaxChannels
	}
	if n == 2 {
		return uint8(frame & 1)
	}
	run := frame / uint32(n)
	pos := frame % uint32(n)
	var perm, prev [HopMaxChannels]uint8
	shuffle(perm[:n], seed, run)
	if run > 0 {
		shuffle(prev[:n], seed, run-1)
		if perm[0] == prev[n-1] {
			perm[0], perm[1] = perm[1], perm[0]
		}
	}
	return perm[pos]
}

// SipHash24 is SipHash-2-4, the keyed hash behind the join tags.
func SipHash24(key *[KeyBytes]byte, data []byte) uint64 {
	le := func(p []byte) uint64 {
		var v uint64
		for i := 7; i >= 0; i-- {
			v = v<<8 | uint64(p[i])
		}
		return v
	}
	k0, k1 := le(key[0:8]), le(key[8:16])
	v0 := 0x736f6d6570736575 ^ k0
	v1 := 0x646f72616e646f6d ^ k1
	v2 := 0x6c7967656e657261 ^ k0
	v3 := 0x7465646279746573 ^ k1
	round := func() {
		v0 += v1
		v1 = bits.RotateLeft64(v1, 13)
		v1 ^= v0
		v0 = bits.RotateLeft64(v0, 32)
		v2 += v3
		v3 = bits.RotateLeft64(v3, 16)
		v3 ^= v2
		v0 += v3
		v3 = bits.RotateLeft64(v3, 21)
		v3 ^= v0
		v2 += v1
		v1 = bits.RotateLeft64(v1, 17)
		v1 ^= v2
		v2 = bits.RotateLeft64(v2, 32)
	}
	blocks := len(data) / 8
	for i := 0; i < blocks; i++ {
		m := le(data[8*i:])
		v3 ^= m
		round()
		round()
		v0 ^= m
	}
	b := uint64(len(data)&0xff) << 56
	for i, c := range data[8*blocks:] {
		b |= uint64(c) << (8 * uint(i))
	}
	v3 ^= b
	round()
	round()
	v0 ^= b
	v2 ^= 0xff
	round()
	round()
	round()
	round()
	return v0 ^ v1 ^ v2 ^ v3
}

// MAC32 is the 32-bit tag carried in packets: the low half of the hash.
func MAC32(key *[KeyBytes]byte, data []byte) uint32 {
	return uint32(SipHash24(key, data))
}
