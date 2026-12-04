// Package serve is the mixer server's network loop: Up datagrams in from every base, a mix
// per frame through the engine, Down datagrams back (docs/PROTOCOL.md, "Base and server").
//
// Bases keep the frame clock. A frame is mixed as soon as every base heard from in the last
// second has sent its Up for it, or Deadline after the first one arrived, whichever is
// sooner; a base whose Up comes later than that missed the frame (counted as late). Frames are
// mixed in order. One goroutine does everything, so the engine needs no locks.
package serve

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net"
	"os"
	"sort"
	"sync"
	"time"

	"opentheatrecomms/server/engine"
	"opentheatrecomms/server/wire"
)

const baseTimeout = time.Second // a base silent this long is no longer waited for

type base struct {
	addr     *net.UDPAddr
	netID    uint16
	lastSeen time.Time
	late     uint64
	frames   uint64
	roster   map[uint8][wire.UIDBytes]byte // pack ID -> permanent ID, from its latest Roster
}

type pending struct {
	first time.Time
	cells map[uint8][]wire.Up
}

// BaseStatus is one base as the server sees it.
type BaseStatus struct {
	Cell     uint8
	NetID    uint16
	Addr     string
	Frames   uint64 // datagrams received
	Late     uint64 // arrived after their frame was mixed
	LastSeen time.Time
}

// PackStatus is one pack: the engine's counts, its permanent ID ("" until its base's roster
// names it) and its name from the configuration.
type PackStatus struct {
	engine.Stats
	UID  string
	Name string
}

// PackConfig is what the server keeps for one pack, by its permanent ID, in the config file.
type PackConfig struct {
	Name    string         `json:"name"`
	Profile engine.Profile `json:"keys"`
}

// Check says what is wrong with a configuration, if anything.
func (c PackConfig) Check() error {
	if len(c.Name) > wire.NameMax {
		return fmt.Errorf("name longer than %d characters", wire.NameMax)
	}
	for i := 0; i < len(c.Name); i++ {
		if c.Name[i] < 0x20 || c.Name[i] > 0x7e {
			return errors.New("name: letters, digits, spaces and punctuation only")
		}
	}
	for k, kp := range c.Profile {
		if kp.Channel >= 16 {
			return fmt.Errorf("key %d: channel %d (1 to 16)", k+1, kp.Channel+1)
		}
	}
	return nil
}

// Snapshot is the show right now, for the web page. Taken by the network loop five times a
// second, so reading it never touches the engine.
type Snapshot struct {
	Time     time.Time
	Frame    uint32
	MixMs    float64 // how long the last frame's mix took
	MixMaxMs float64 // the longest in the last second
	Bases    []BaseStatus
	Packs    []PackStatus
}

// Server mixes for every base that sends to it.
type Server struct {
	Deadline   time.Duration // wait at most this long for every base's Up (default 6 ms)
	StatsEvery time.Duration // log each pack's loss this often (0: never)
	Logf       func(format string, args ...any)
	ConfigPath string // where names and key profiles are kept ("" for nowhere)

	config     map[string]PackConfig // by permanent ID
	do         chan func()
	nextConfig time.Time

	conn    *net.UDPConn
	eng     *engine.Engine
	bases   map[uint8]*base
	frames  map[uint32]*pending
	mixed   uint32 // the last frame mixed
	started bool
	buf     []byte

	snapMu   sync.Mutex
	snap     Snapshot
	nextSnap time.Time

	// Mix times: the last; the longest this second, and in the second before (shown); the
	// longest since the last log line.
	mixLast, mixMax, mixShown, mixMaxLog time.Duration
	nextMaxReset                         time.Time
}

// Status is the latest snapshot. Safe from any goroutine.
func (s *Server) Status() Snapshot {
	s.snapMu.Lock()
	defer s.snapMu.Unlock()
	return s.snap
}

func (s *Server) takeSnapshot(now time.Time) {
	if now.After(s.nextMaxReset) {
		s.nextMaxReset = now.Add(time.Second)
		s.mixShown, s.mixMax = s.mixMax, 0
	}
	snap := Snapshot{Time: now, Frame: s.mixed, MixMs: ms(s.mixLast), MixMaxMs: ms(max(s.mixShown, s.mixMax))}
	for _, st := range s.eng.Stats() {
		ps := PackStatus{Stats: st}
		if b := s.bases[st.Pack.Cell]; b != nil {
			if uid, ok := b.roster[st.Pack.ID]; ok {
				ps.UID = uidString(uid)
				ps.Name = s.config[ps.UID].Name
			}
		}
		snap.Packs = append(snap.Packs, ps)
	}
	for cell, b := range s.bases {
		addr := ""
		if b.addr != nil {
			addr = b.addr.String()
		}
		snap.Bases = append(snap.Bases, BaseStatus{Cell: cell, NetID: b.netID, Addr: addr, Frames: b.frames,
			Late: b.late, LastSeen: b.lastSeen})
	}
	sort.Slice(snap.Bases, func(i, j int) bool { return snap.Bases[i].Cell < snap.Bases[j].Cell })
	s.snapMu.Lock()
	defer s.snapMu.Unlock()
	s.snap = snap
}

func ms(d time.Duration) float64 { return float64(d.Microseconds()) / 1000 }

// New listens on addr ("127.0.0.1:0" for any free port) and mixes with eng.
func New(addr string, eng *engine.Engine) (*Server, error) {
	ua, err := net.ResolveUDPAddr("udp", addr)
	if err != nil {
		return nil, err
	}
	conn, err := net.ListenUDP("udp", ua)
	if err != nil {
		return nil, err
	}
	return &Server{Deadline: 6 * time.Millisecond, Logf: log.Printf, conn: conn, eng: eng,
		bases: map[uint8]*base{}, frames: map[uint32]*pending{}, buf: make([]byte, 2048),
		config: map[string]PackConfig{}, do: make(chan func(), 8)}, nil
}

// LoadConfig reads the config file (ConfigPath), if there is one. Call before Run.
func (s *Server) LoadConfig() error {
	if s.ConfigPath == "" {
		return nil
	}
	b, err := os.ReadFile(s.ConfigPath)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	// A damaged file must not stop the show: keep the packs that read cleanly, move the file
	// aside so nothing is lost, and store the good ones again; the rest mix by the default
	// profile until set on the page. The error is for the log.
	cfg := map[string]PackConfig{}
	var bad error
	if err := json.Unmarshal(b, &cfg); err != nil {
		cfg, bad = map[string]PackConfig{}, err
	}
	for uid, c := range cfg {
		if err := c.Check(); err != nil {
			delete(cfg, uid)
			bad = errors.Join(bad, fmt.Errorf("pack %s: %w", uid, err))
		}
	}
	s.config = cfg
	if bad == nil {
		return nil
	}
	aside := s.ConfigPath + ".bad-" + time.Now().Format("20060102-150405")
	if err := os.Rename(s.ConfigPath, aside); err != nil {
		return fmt.Errorf("%s: %w (and moving it aside: %v)", s.ConfigPath, bad, err)
	}
	if err := s.saveConfig(); err != nil {
		return fmt.Errorf("%s: %w (moved to %s; storing the rest: %v)", s.ConfigPath, bad, aside, err)
	}
	return fmt.Errorf("%s: %w (moved to %s; started with the %d packs that read cleanly)", s.ConfigPath, bad, aside, len(cfg))
}

func (s *Server) saveConfig() error {
	if s.ConfigPath == "" {
		return nil
	}
	b, err := json.MarshalIndent(s.config, "", "  ")
	if err != nil {
		return err
	}
	tmp := s.ConfigPath + ".new"
	if err := os.WriteFile(tmp, b, 0o644); err != nil {
		return err
	}
	return os.Rename(tmp, s.ConfigPath) // all or nothing, even if the power goes
}

// Configure sets a pack's name and keys (by permanent ID), stores them and puts them into
// effect: the keys at once, the name at the base's next Config datagram. Safe from any
// goroutine while Run runs.
func (s *Server) Configure(uid string, c PackConfig) error {
	if err := c.Check(); err != nil {
		return err
	}
	res := make(chan error, 1)
	select {
	case s.do <- func() {
		s.config[uid] = c
		s.applyProfiles()
		s.nextConfig = time.Time{} // send names now
		res <- s.saveConfig()
	}:
	case <-time.After(2 * time.Second):
		return errors.New("server busy")
	}
	select {
	case err := <-res:
		return err
	case <-time.After(2 * time.Second):
		return errors.New("server busy")
	}
}

func uidString(uid [wire.UIDBytes]byte) string {
	return fmt.Sprintf("%02x:%02x:%02x:%02x:%02x:%02x", uid[0], uid[1], uid[2], uid[3], uid[4], uid[5])
}

// applyProfiles gives every pack the engine knows its configured keys.
func (s *Server) applyProfiles() {
	for cell, b := range s.bases {
		for id, uid := range b.roster {
			if c, ok := s.config[uidString(uid)]; ok {
				s.eng.SetProfile(engine.PackKey{Cell: cell, ID: id}, c.Profile)
			}
		}
	}
}

// sendConfig: each base gets its packs' keys and names: for a pack set up on the page, what it
// was given there; for any other, the default it is mixed by.
func (s *Server) sendConfig() {
	var out []byte
	for cell, b := range s.bases {
		if b.addr == nil || len(b.roster) == 0 {
			continue
		}
		settings := make([]wire.Setting, 0, len(b.roster))
		for id, uid := range b.roster {
			st := wire.Setting{PackID: id, Keys: engine.DefaultProfile}
			if c, ok := s.config[uidString(uid)]; ok {
				st.Keys, st.Name = c.Profile, c.Name
			}
			settings = append(settings, st)
		}
		sort.Slice(settings, func(i, j int) bool { return settings[i].PackID < settings[j].PackID })
		var err error
		if out, err = wire.AppendConfig(out[:0], wire.Header{NetID: b.netID, CellID: cell, Frame: s.mixed}, settings); err == nil {
			s.conn.WriteToUDP(out, b.addr)
		}
	}
}

// Addr is where the server listens.
func (s *Server) Addr() *net.UDPAddr { return s.conn.LocalAddr().(*net.UDPAddr) }

// Run serves until ctx is done.
func (s *Server) Run(ctx context.Context) error {
	defer s.conn.Close()
	go func() { <-ctx.Done(); s.conn.SetReadDeadline(time.Now()) }()
	nextStats := time.Now().Add(s.StatsEvery)
	var ups []wire.Up
	var members []wire.Member
	defer func() { s.takeSnapshot(time.Now()) }() // the last state stays readable
	for ctx.Err() == nil {
		wait := time.Now().Add(100 * time.Millisecond)
		for _, p := range s.frames {
			if d := p.first.Add(s.Deadline); d.Before(wait) {
				wait = d
			}
		}
		s.conn.SetReadDeadline(wait)
		n, from, err := s.conn.ReadFromUDP(s.buf)
		now := time.Now()
		if err != nil {
			var ne net.Error
			if !errors.As(err, &ne) || !ne.Timeout() {
				return err
			}
		} else {
			var h wire.Header
			if h, ups, err = wire.ParseUp(s.buf[:n], ups); err == nil {
				s.take(h, ups, from, now)
			} else if h, members, err = wire.ParseRoster(s.buf[:n], members); err == nil {
				s.takeRoster(h, members)
			}
		}
		s.flush(now, false)
		for len(s.do) > 0 { // changes from the web page, between frames
			(<-s.do)()
		}
		if now.After(s.nextConfig) {
			s.nextConfig = now.Add(time.Second)
			s.sendConfig()
		}
		if now.After(s.nextSnap) {
			s.nextSnap = now.Add(200 * time.Millisecond)
			s.takeSnapshot(now)
		}
		if s.StatsEvery > 0 && now.After(nextStats) {
			nextStats = now.Add(s.StatsEvery)
			s.logStats()
		}
	}
	return nil
}

func (s *Server) take(h wire.Header, ups []wire.Up, from *net.UDPAddr, now time.Time) {
	b := s.bases[h.CellID]
	if b == nil {
		b = &base{}
		s.bases[h.CellID] = b
		s.Logf("base: cell %d (network %d) at %v", h.CellID, h.NetID, from)
	}
	b.addr, b.netID, b.lastSeen = from, h.NetID, now
	b.frames++
	if s.started && int32(h.Frame-s.mixed) <= 0 {
		b.late++ // that frame is already mixed
		return
	}
	p := s.frames[h.Frame]
	if p == nil {
		p = &pending{first: now, cells: map[uint8][]wire.Up{}}
		s.frames[h.Frame] = p
	}
	// The datagram buffer is reused: keep copies.
	cp := make([]wire.Up, len(ups))
	for i, u := range ups {
		cp[i] = u
		cp[i].Audio = append([]byte(nil), u.Audio...)
	}
	p.cells[h.CellID] = cp
}

// takeRoster: the base's packs now. Only for a base already sending frames.
func (s *Server) takeRoster(h wire.Header, members []wire.Member) {
	b := s.bases[h.CellID]
	if b == nil {
		return
	}
	b.roster = make(map[uint8][wire.UIDBytes]byte, len(members))
	for _, m := range members {
		b.roster[m.PackID] = m.UID
	}
	s.applyProfiles() // a pack that has just joined gets its keys
}

// complete: every base heard from lately has reported for this frame.
func (s *Server) complete(p *pending, now time.Time) bool {
	for cell, b := range s.bases {
		if now.Sub(b.lastSeen) < baseTimeout {
			if _, ok := p.cells[cell]; !ok {
				return false
			}
		}
	}
	return true
}

func (s *Server) flush(now time.Time, all bool) {
	for len(s.frames) > 0 {
		order := make([]uint32, 0, len(s.frames))
		for f := range s.frames {
			order = append(order, f)
		}
		sort.Slice(order, func(i, j int) bool { return int32(order[i]-order[j]) < 0 })
		f := order[0]
		p := s.frames[f]
		// A later frame ready, or this one out of time: mix this one with what it has.
		ready := all || s.complete(p, now) || now.Sub(p.first) >= s.Deadline
		for _, g := range order[1:] {
			ready = ready || s.complete(s.frames[g], now)
		}
		if !ready {
			return
		}
		delete(s.frames, f)
		s.mix(f, p)
	}
}

func (s *Server) mix(f uint32, p *pending) {
	s.mixed, s.started = f, true
	t0 := time.Now()
	downs, err := s.eng.Frame(f, p.cells)
	s.mixLast = time.Since(t0)
	s.mixMax = max(s.mixMax, s.mixLast)
	s.mixMaxLog = max(s.mixMaxLog, s.mixLast)
	if err != nil {
		s.Logf("mix frame %d: %v", f, err)
		return
	}
	var out []byte
	for cell, d := range downs {
		b := s.bases[cell]
		if b == nil || b.addr == nil {
			continue
		}
		out, err = wire.AppendDown(out[:0], wire.Header{NetID: b.netID, CellID: cell, Frame: f + 1}, d)
		if err != nil {
			s.Logf("frame %d cell %d: %v", f, cell, err)
			continue
		}
		s.conn.WriteToUDP(out, b.addr)
	}
}

func (s *Server) logStats() {
	s.Logf("mix: last %.2f ms, longest since the last report %.2f ms", ms(s.mixLast), ms(s.mixMaxLog))
	s.mixMaxLog = 0
	for cell, b := range s.bases {
		s.Logf("base cell %d: %d frames, %d late", cell, b.frames, b.late)
	}
	for _, st := range s.eng.Stats() {
		total := st.Heard + st.Missing
		loss := 0.0
		if total > 0 {
			loss = 100 * float64(st.Missing) / float64(total)
		}
		s.Logf("pack %d/%d: uplinks heard %d, lost %d (%.2f %%), filled in %d | battery %d %% | %d dBm",
			st.Pack.Cell, st.Pack.ID, st.Heard, st.Missing, loss, st.Concealed, st.Battery, st.RSSI)
	}
}

// String sums up the latest snapshot.
func (s *Server) String() string {
	st := s.Status()
	return fmt.Sprintf("%d bases, %d packs, last frame %d", len(st.Bases), len(st.Packs), st.Frame)
}
