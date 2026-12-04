// Package engine mixes the show one frame at a time: every pack's uplink in (from every
// base), every pack's downlink out. It is the server's heart and is meant to behave like the
// base's own mixer in standalone mode, so a pack cannot tell which one it is talking through.
//
// Each pack has four keys; each key talks and listens on a channel (Profile). A pack hears
// every other pack talking on a channel one of its keys listens to, at that key's listen
// level, never itself (mix.Listener does the sums). A double-tap calls: every pack listening
// on that key's channel gets the call, and Reply (Function held) then talks privately to the
// last caller. An uplink lost on the way is concealed by Opus for up to MaxConcealed frames.
//
// Frame does not keep the slices it is given and allocates only when a new pack appears.
package engine

import (
	"sort"

	"opentheatrecomms/server/mix"
	"opentheatrecomms/server/opus"
	"opentheatrecomms/server/protocol"
	"opentheatrecomms/server/wire"
)

const (
	Keys           = 4
	DefaultLevel   = 10  // listen level until the pack sends its own (0..15)
	MaxConcealed   = 3   // frames of a lost talker filled in by Opus before going quiet
	ForgetFrames   = 250 // a pack not heard for 5 s is forgotten
	callHoldFrames = 25  // a call shows for at least 0.5 s after the double-tap
)

// KeyProfile is what one talk key does: the air protocol's, so the profile mixed by is the one
// the pack is sent.
type KeyProfile = protocol.KeyProfile

// Profile is a pack's four keys.
type Profile [Keys]KeyProfile

// DefaultProfile: key n talks and listens on channel n-1.
var DefaultProfile = Profile(protocol.DefaultKeyProfile)

// PackKey names a pack: pack IDs are given out per cell.
type PackKey struct {
	Cell uint8
	ID   uint8
}

// Stats is one pack's counts since it was first heard, and how it is right now.
type Stats struct {
	Pack      PackKey
	Heard     uint64 // uplinks heard
	Missing   uint64 // frames its base reported without it
	Concealed uint64 // of those, filled in by Opus
	Battery   uint8
	Charging  bool
	RSSI      int8
	// Now: as of the last frame mixed.
	Keys      uint8       // talk keys open
	Reply     bool        // talking to its last caller
	Peak      int16       // loudest sample of its audio this frame, 0 when silent
	Levels    [Keys]uint8 // its listen levels
	Profile   Profile     // its keys
	LastHeard uint32      // frame
}

type pack struct {
	key      PackKey
	index    uint8 // listener ID for Reply, 1..254
	profile  Profile
	levels   [Keys]uint8
	dec      *opus.Decoder
	enc      *opus.Encoder
	listener mix.Listener

	lastHeard  uint32
	keys       uint8 // talk keys this frame (or the last heard, when concealing)
	reply      bool
	calls      uint8
	talking    bool   // had audio in the last frame heard
	talkSince  uint32 // the frame its keys opened, for "who started first"
	concealed  int    // frames in a row filled in
	lastCaller uint8  // index of the pack that last called this one, 0 none
	call       wireCall
	stats      Stats

	pcm   [mix.FrameSamples]int16
	have  bool // pcm holds this frame's audio
	mixed [mix.FrameSamples]int16
	out   [wire.MaxAudio]byte
}

type wireCall struct {
	from  uint8 // caller's pack ID (in its own cell)
	index uint8
	keys  uint8
	until uint32 // shown until this frame
}

// Engine holds every pack's codecs and state.
type Engine struct {
	cfg     opus.Config
	packs   map[PackKey]*pack
	order   []*pack // by cell then pack ID: the order sources are mixed in
	sources []mix.Source
	srcPack []*pack
	frame   uint32
	nextIdx uint8
}

// New makes an engine whose mixes are encoded with cfg (opus.DefaultConfig if zero).
func New(cfg opus.Config) *Engine {
	if cfg.Bitrate == 0 {
		cfg = opus.DefaultConfig
	}
	return &Engine{cfg: cfg, packs: map[PackKey]*pack{}}
}

// SetProfile changes a pack's keys (from the configuration). A pack's listen levels come with
// its uplinks (wire.Up.Levels), set by its own dials.
func (e *Engine) SetProfile(k PackKey, p Profile) {
	if pk := e.packs[k]; pk != nil {
		pk.profile = p
	}
}

// Stats returns every pack's counters, in pack order.
func (e *Engine) Stats() []Stats {
	out := make([]Stats, 0, len(e.order))
	for _, p := range e.order {
		s := p.stats
		s.Keys, s.Reply, s.Levels, s.LastHeard, s.Profile = p.keys, p.reply, p.levels, p.lastHeard, p.profile
		if p.lastHeard != e.frame {
			s.Keys, s.Reply = 0, false
		}
		s.Peak = 0
		if p.have {
			for _, v := range p.pcm {
				if v < 0 {
					v = -(v + 1)
				}
				s.Peak = max(s.Peak, v)
			}
		}
		out = append(out, s)
	}
	return out
}

func (e *Engine) add(k PackKey) (*pack, error) {
	dec, err := opus.NewDecoder()
	if err != nil {
		return nil, err
	}
	enc, err := opus.NewEncoder(e.cfg)
	if err != nil {
		dec.Close()
		return nil, err
	}
	for used := true; used; {
		e.nextIdx++
		if e.nextIdx == 0 || e.nextIdx == mix.Nobody {
			e.nextIdx = 1
		}
		used = false
		for _, o := range e.order {
			used = used || o.index == e.nextIdx
		}
	}
	p := &pack{key: k, index: e.nextIdx, profile: DefaultProfile, dec: dec, enc: enc}
	for i := range p.levels {
		p.levels[i] = DefaultLevel
	}
	p.stats.Pack = k
	e.packs[k] = p
	e.order = append(e.order, p)
	sort.Slice(e.order, func(i, j int) bool {
		a, b := e.order[i].key, e.order[j].key
		return a.Cell < b.Cell || (a.Cell == b.Cell && a.ID < b.ID)
	})
	return p, nil
}

func (e *Engine) remove(p *pack) {
	p.dec.Close()
	p.enc.Close()
	delete(e.packs, p.key)
	for i, o := range e.order {
		if o == p {
			e.order = append(e.order[:i], e.order[i+1:]...)
			break
		}
	}
}

// channels of the keys in mask that talk; and of every key that listens.
func (p *pack) talkChannels(mask uint8) uint16 {
	var c uint16
	for k := 0; k < Keys; k++ {
		if mask&(1<<k) != 0 && p.profile[k].Talk {
			c |= 1 << p.profile[k].Channel
		}
	}
	return c
}

// keysOn: this pack's listening keys on any of the channels.
func (p *pack) keysOn(channels uint16) uint8 {
	var m uint8
	for k := 0; k < Keys; k++ {
		if p.profile[k].Listen && channels&(1<<p.profile[k].Channel) != 0 {
			m |= 1 << k
		}
	}
	return m
}

// Frame mixes frame n. cells holds each reporting base's uplinks for frame n; the answer holds
// each of those bases' downlinks, to send in frame n+1. A pack its base reported without
// counts as lost for this frame. The downlinks' audio points into the engine's own buffers:
// encode them before the next call.
func (e *Engine) Frame(n uint32, cells map[uint8][]wire.Up) (map[uint8][]wire.Down, error) {
	e.frame = n
	// Who was heard, and their audio.
	for _, p := range e.order {
		p.have = false
	}
	for cell, ups := range cells {
		for i := range ups {
			u := &ups[i]
			k := PackKey{cell, u.PackID}
			p := e.packs[k]
			if p == nil {
				var err error
				if p, err = e.add(k); err != nil {
					return nil, err
				}
			}
			p.lastHeard = n
			if u.Keys != 0 && p.keys == 0 {
				p.talkSince = n
			}
			p.keys, p.reply, p.calls = u.Keys, u.Reply, u.Calls
			if u.LevelsKnown {
				p.levels = u.Levels
			}
			p.stats.Heard++
			p.stats.Battery, p.stats.Charging, p.stats.RSSI = u.Battery, u.Charging, u.RSSI
			p.concealed = 0
			p.talking = len(u.Audio) > 0
			if p.talking && p.dec.Decode(u.Audio, p.pcm[:]) == nil {
				p.have = true
			}
		}
	}
	for _, p := range append([]*pack(nil), e.order...) {
		if p.lastHeard == n {
			continue
		}
		if _, reported := cells[p.key.Cell]; reported {
			p.stats.Missing++
			if p.talking && p.concealed < MaxConcealed && p.dec.DecodeLost(p.pcm[:]) == nil {
				p.concealed++
				p.stats.Concealed++
				p.have = true
			} else {
				p.talking = false
			}
		}
		if n-p.lastHeard >= ForgetFrames {
			e.remove(p)
		}
	}

	// Calls: a key calling reaches every other pack listening on its channel.
	for _, from := range e.order {
		if from.lastHeard != n || from.calls == 0 {
			continue
		}
		ch := from.talkChannels(from.calls)
		for _, to := range e.order {
			if to == from {
				continue
			}
			if keys := to.keysOn(ch); keys != 0 {
				to.call = wireCall{from: from.key.ID, index: from.index, keys: keys, until: n + callHoldFrames}
				to.lastCaller = from.index
			}
		}
	}

	// Sources, then each listener's mix.
	e.sources, e.srcPack = e.sources[:0], e.srcPack[:0]
	for _, p := range e.order {
		if !p.have {
			continue
		}
		s := mix.Source{PCM: p.pcm[:], TalkChannels: p.talkChannels(p.keys), PrivateTo: mix.Nobody}
		if p.reply && p.lastCaller != 0 {
			s.PrivateTo = p.lastCaller
		}
		e.sources = append(e.sources, s)
		e.srcPack = append(e.srcPack, p)
	}
	out := make(map[uint8][]wire.Down, len(cells))
	for _, p := range e.order {
		if _, reported := cells[p.key.Cell]; !reported {
			continue
		}
		l := &p.listener
		l.ID = p.index
		l.OwnSource = -1
		for i, sp := range e.srcPack {
			if sp == p {
				l.OwnSource = i
			}
		}
		l.ListenChannels = 0
		l.Gain = [mix.Channels]uint16{}
		for k := 0; k < Keys; k++ {
			if !p.profile[k].Listen {
				continue
			}
			c := p.profile[k].Channel
			l.ListenChannels |= 1 << c
			if g := mix.LevelGain(p.levels[k]); g > l.Gain[c] {
				l.Gain[c] = g
			}
		}
		heard, active := l.Mix(e.sources, p.mixed[:])
		d := wire.Down{PackID: p.key.ID, Activity: p.keysOn(active)}
		// Who is talking on each of its keys' channels: whoever started first, never itself.
		for k := 0; k < Keys; k++ {
			if !p.profile[k].Listen {
				continue
			}
			var first *pack
			for i, sp := range e.srcPack {
				if sp != p && e.sources[i].TalkChannels&(1<<p.profile[k].Channel) != 0 &&
					(first == nil || int32(sp.talkSince-first.talkSince) < 0) {
					first = sp
				}
			}
			if first != nil {
				d.Talkers[k] = first.key.ID
			}
		}
		if int32(p.call.until-n) > 0 {
			d.Call, d.CallerID, d.CallKeys = true, p.call.from, p.call.keys
		}
		if heard {
			if m, err := p.enc.Encode(p.mixed[:], p.out[:]); err == nil && m > 0 {
				d.Audio = p.out[:m]
			}
		}
		out[p.key.Cell] = append(out[p.key.Cell], d)
	}
	return out, nil
}

// Close frees every pack's codecs.
func (e *Engine) Close() {
	for _, p := range append([]*pack(nil), e.order...) {
		e.remove(p)
	}
}
