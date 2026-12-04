// Package sim is a base station with simulated packs, talking to the mixer server over UDP
// as a real base will (wire.Up out, wire.Down back). For developing the server before every
// board exists, and for testing it end to end.
//
// Each pack has a tone of its own and takes a turn talking on one of its keys (pack n on key
// ((n-1) mod 4) + 1), TalkFrames at a time; the first pack also calls once. Uplinks can be lost
// on purpose. The report says, for each pack, how many downlinks came back in time, how many
// carried audio while someone else was talking, and whether it ever heard audio while it was
// the only one talking (it must not: a pack never hears itself).
package sim

import (
	"context"
	"fmt"
	"math"
	"math/rand"
	"net"
	"strings"
	"time"

	"opentheatrecomms/server/opus"
	"opentheatrecomms/server/protocol"
	"opentheatrecomms/server/wire"
)

// Config is one simulated base.
type Config struct {
	Server     string        // the server's UDP address
	NetID      uint16        // network ID in the datagrams
	Cell       uint8         // cell ID
	Packs      int           // 1..12
	Frames     int           // how many frames to run
	Tick       time.Duration // frame period: 20 ms is real time; tests run faster
	LossPct    int           // uplinks thrown away on purpose, 0..90
	TalkFrames int           // each pack's turn (default 100: 2 s)
	Seed       int64
}

// PackReport is what one pack saw.
type PackReport struct {
	ID            uint8
	Downlinks     int                                   // came back for the frame they were meant for
	Late          int                                   // came back for a frame already past
	HeardOthers   int                                   // frames with audio while another pack was talking
	OthersTalking int                                   // frames another pack was talking (the most it could have heard)
	HeardItself   int                                   // frames with audio while only it was talking: must be 0
	Calls         int                                   // downlinks showing a call
	Name          string                                // the latest name the server sent for it
	Keys          [protocol.NumKeys]protocol.KeyProfile // and its keys
	Configured    bool                                  // a Config datagram has named this pack
}

// Report is the whole run.
type Report struct {
	Frames int
	Packs  []PackReport
}

func (r Report) String() string {
	var b strings.Builder
	fmt.Fprintf(&b, "%d frames\n", r.Frames)
	for _, p := range r.Packs {
		keys := "?"
		if p.Configured {
			keys = fmt.Sprintf("%v, %v, %v, %v", p.Keys[0], p.Keys[1], p.Keys[2], p.Keys[3])
		}
		fmt.Fprintf(&b, "pack %d: downlinks %d (%.1f %%), late %d | heard others %d of %d | heard itself %d | calls %d | name %q | keys %s\n",
			p.ID, p.Downlinks, 100*float64(p.Downlinks)/float64(max(r.Frames, 1)), p.Late, p.HeardOthers,
			p.OthersTalking, p.HeardItself, p.Calls, p.Name, keys)
	}
	return b.String()
}

type pack struct {
	id    uint8
	key   uint8
	hz    float64
	phase float64
	enc   *opus.Encoder
	rep   PackReport
}

// talker: whose turn it is in frame n (index into packs).
func talker(n, packs, turn int) int { return (n / turn) % packs }

// Run runs the base for cfg.Frames frames and reports.
func Run(ctx context.Context, cfg Config) (Report, error) {
	if cfg.Packs < 1 || cfg.Packs > wire.MaxEntries || cfg.Frames < 1 || cfg.LossPct < 0 || cfg.LossPct > 90 {
		return Report{}, fmt.Errorf("sim: bad config %+v", cfg)
	}
	if cfg.Tick == 0 {
		cfg.Tick = 20 * time.Millisecond
	}
	if cfg.TalkFrames == 0 {
		cfg.TalkFrames = 100
	}
	if cfg.Cell == 0 {
		cfg.Cell = 1
	}
	srv, err := net.ResolveUDPAddr("udp", cfg.Server)
	if err != nil {
		return Report{}, err
	}
	conn, err := net.DialUDP("udp", nil, srv)
	if err != nil {
		return Report{}, err
	}
	defer conn.Close()

	packs := make([]*pack, cfg.Packs)
	for i := range packs {
		enc, err := opus.NewEncoder(opus.Config{Bitrate: 24000, Complexity: 1, FEC: true, ExpectedLossPct: 10,
			VBR: true, MaxFrameBytes: opus.MaxBytes, AudioHz: 6000})
		if err != nil {
			return Report{}, err
		}
		defer enc.Close()
		packs[i] = &pack{id: uint8(i + 1), key: uint8(1 << (i % 4)), hz: 300 + 70*float64(i), enc: enc}
		packs[i].rep.ID = packs[i].id
	}

	// Downlinks arrive on their own goroutine; the frame loop reads them between ticks.
	type got struct {
		frame    uint32
		downs    []wire.Down
		settings []wire.Setting // a Config datagram instead
	}
	in := make(chan got, 64)
	go func() {
		buf := make([]byte, 2048)
		for {
			n, err := conn.Read(buf)
			if err != nil {
				close(in)
				return
			}
			if h, sts, err := wire.ParseConfig(buf[:n], nil); err == nil && h.CellID == cfg.Cell {
				in <- got{settings: sts}
				continue
			}
			h, downs, err := wire.ParseDown(buf[:n], nil)
			if err != nil || h.CellID != cfg.Cell {
				continue
			}
			for i := range downs {
				downs[i].Audio = append([]byte(nil), downs[i].Audio...)
			}
			in <- got{frame: h.Frame, downs: downs}
		}
	}()

	rng := rand.New(rand.NewSource(cfg.Seed))
	tick := time.NewTicker(cfg.Tick)
	defer tick.Stop()
	var out []byte
	var pcm [opus.FrameSamples]int16
	buf := make([]byte, opus.MaxBytes)
	const settle = 10 // frames at the start of each turn while the codecs settle
	frame := uint32(1000)
	for n := 0; n < cfg.Frames; n++ {
		select {
		case <-ctx.Done():
			return Report{}, ctx.Err()
		case <-tick.C:
		}
		// What came back since the last tick: meant for this frame's downlink slots.
	drain:
		for {
			select {
			case g, ok := <-in:
				if !ok {
					break drain
				}
				for _, st := range g.settings {
					if int(st.PackID) >= 1 && int(st.PackID) <= len(packs) {
						r := &packs[st.PackID-1].rep
						r.Name, r.Keys, r.Configured = st.Name, st.Keys, true
					}
				}
				if g.settings != nil {
					continue
				}
				m := int(g.frame) - 1000 // the frame index these downlinks are for
				for _, d := range g.downs {
					if int(d.PackID) < 1 || int(d.PackID) > len(packs) {
						continue
					}
					p := packs[d.PackID-1]
					if m < n-1 {
						p.rep.Late++
						continue
					}
					p.rep.Downlinks++
					if d.Call {
						p.rep.Calls++
					}
					// The mix answers frame m-1's uplinks.
					who := talker(m-1, len(packs), cfg.TalkFrames)
					fresh := (m-1)%cfg.TalkFrames >= settle
					if !fresh || m-1 < 0 {
						continue
					}
					if who == int(d.PackID-1) {
						if len(d.Audio) > 0 {
							p.rep.HeardItself++
						}
					} else {
						p.rep.OthersTalking++
						if len(d.Audio) > 0 {
							p.rep.HeardOthers++
						}
					}
				}
			default:
				break drain
			}
		}
		// This frame's uplinks.
		who := talker(n, len(packs), cfg.TalkFrames)
		ups := make([]wire.Up, 0, len(packs))
		for i, p := range packs {
			u := wire.Up{PackID: p.id, Battery: uint8(90 - i), RSSI: int8(-55 - 3*i),
				Levels: [4]uint8{10, 10, 10, 10}, LevelsKnown: true}
			if i == who {
				u.Keys = p.key
				for s := range pcm {
					pcm[s] = int16(8000 * math.Sin(p.phase))
					p.phase += 2 * math.Pi * p.hz / opus.SampleRate
				}
				m, err := p.enc.Encode(pcm[:], buf)
				if err != nil {
					return Report{}, err
				}
				u.Audio = append([]byte(nil), buf[:m]...)
			}
			if i == 0 && n == cfg.TalkFrames/2 {
				u.Calls = 0x1 // pack 1 calls on key 1, once
			}
			if rng.Intn(100) < cfg.LossPct {
				continue // lost on the way to the base
			}
			ups = append(ups, u)
		}
		if n%50 == 1 { // the roster once a second, after the first frame has introduced the base
			members := make([]wire.Member, len(packs))
			for i, p := range packs {
				members[i] = wire.Member{PackID: p.id, UID: [wire.UIDBytes]byte{0x02, 0, 0, 0, cfg.Cell, p.id}}
			}
			out, _ = wire.AppendRoster(out[:0], wire.Header{NetID: cfg.NetID, CellID: cfg.Cell, Frame: frame + uint32(n)}, members)
			if _, err := conn.Write(out); err != nil {
				return Report{}, err
			}
		}
		out, err = wire.AppendUp(out[:0], wire.Header{NetID: cfg.NetID, CellID: cfg.Cell, Frame: frame + uint32(n)}, ups)
		if err != nil {
			return Report{}, err
		}
		if _, err := conn.Write(out); err != nil {
			return Report{}, err
		}
	}
	rep := Report{Frames: cfg.Frames}
	for _, p := range packs {
		rep.Packs = append(rep.Packs, p.rep)
	}
	return rep, nil
}
