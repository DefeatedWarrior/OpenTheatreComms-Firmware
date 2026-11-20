// Package mix makes one personal mix per listener: the Go copy of
// components/otc_audio/src/mix.c, sample for sample (tested against the vectors it writes).
//
// Every source (a pack that is talking, or the programme feed) says which channels it talks
// on. Every listener says which channels it listens to and how loud each is. A listener hears
// each source once, at the level of the loudest channel they share, and never hears itself
// (sidetone is done in the pack). A source can also talk privately to one listener (Reply),
// which needs no shared channel and comes through at full level.
package mix

const (
	Channels     = 16   // channels 0..15, one bit each in a mask
	Unity        = 4096 // gain of 1.0
	Levels       = 16   // listen levels 0 (off) .. 15 (full)
	Nobody       = 0xFF // no private listener
	FrameSamples = 320  // 20 ms at 16 kHz
	fullScale    = 32767
)

// 4096 x 10^(-2 dB x (15 - level) / 20) for level 1..15; level 0 is off.
var levelGain = [Levels]uint16{0, 163, 205, 258, 325, 410, 516, 649, 817, 1029, 1295, 1631, 2053, 2584, 3254, 4096}

// LevelGain is the gain for a listen level: 0 is off, 15 is full, 2 dB a step in between.
// Levels above 15 are full.
func LevelGain(level uint8) uint16 {
	if level >= Levels {
		level = Levels - 1
	}
	return levelGain[level]
}

// Source is one talker's frame.
type Source struct {
	PCM          []int16 // FrameSamples samples, or nil if the source is silent this frame
	TalkChannels uint16  // bit c: talking on channel c
	PrivateTo    uint8   // listener ID to talk to privately, or Nobody
}

// Listener is one person's mix settings, and the limiter state carried between frames.
type Listener struct {
	ID             uint8 // what Source.PrivateTo refers to
	OwnSource      int   // index of this listener's own source in the sources slice, or -1
	ListenChannels uint16
	Gain           [Channels]uint16 // loudness of each channel, Unity = as sent

	limiter int32 // 0 means Unity
}

// LimiterGain is the gain the limiter ended the last frame on (Unity when not limiting).
func (l *Listener) LimiterGain() int32 {
	if l.limiter <= 0 {
		return Unity
	}
	return l.limiter
}

// Mix makes one frame for this listener into out (FrameSamples long; zeros if there is
// nothing to hear). It returns whether there is anything to hear, so the caller can skip
// encoding silence, and the channels this listener listens to that someone is talking on.
// It does not allocate.
func (l *Listener) Mix(sources []Source, out []int16) (heard bool, active uint16) {
	var sum [FrameSamples]int32
	for s := range sources {
		src := &sources[s]
		if src.PCM == nil || s == l.OwnSource {
			continue
		}
		shared := src.TalkChannels & l.ListenChannels
		active |= shared
		// Heard once, at the loudest of the channels in common.
		var gain int32
		for c := 0; c < Channels; c++ {
			if (shared>>c)&1 != 0 && int32(l.Gain[c]) > gain {
				gain = int32(l.Gain[c])
			}
		}
		if src.PrivateTo != Nobody && src.PrivateTo == l.ID && gain < Unity {
			gain = Unity
		}
		if gain == 0 {
			continue
		}
		heard = true
		pcm := src.PCM[:FrameSamples]
		for i := range sum {
			sum[i] += (int32(pcm[i]) * gain) >> 12
		}
	}
	out = out[:FrameSamples]
	if !heard {
		clear(out)
		l.limiter = Unity // let the limiter recover while there is nothing to limit
		return false, active
	}

	// Limiter: several people talking at once can add up past full scale. Rather than clip,
	// turn the whole frame down just enough, sliding from the last frame's gain to this one's
	// so there is no step, and recover slowly afterwards.
	var peak int32
	for _, v := range sum {
		if v < 0 {
			v = -v
		}
		if v > peak {
			peak = v
		}
	}
	start := l.LimiterGain()
	target := int32(Unity)
	if peak > fullScale {
		target = int32((int64(fullScale) << 12) / int64(peak))
	}
	if target > start {
		target = start + (target-start+7)/8 // recover by at most 1/8 of the way per frame
	}
	for i, v := range sum {
		gain := start + int32((int64(target-start)*int64(i))/(FrameSamples-1))
		x := int32((int64(v) * int64(gain)) >> 12)
		// The first samples of a sudden peak can still be over (the slide starts from the
		// old gain): those few are clipped.
		out[i] = int16(min(max(x, -fullScale), fullScale))
	}
	l.limiter = target
	return true, active
}
