package serve

import (
	"context"
	"os"
	"path/filepath"
	"testing"
	"time"

	"opentheatrecomms/server/engine"
	"opentheatrecomms/server/opus"
	"opentheatrecomms/server/protocol"
	"opentheatrecomms/server/sim"
)

// A simulated base with four packs against a real server on the loopback: every pack gets a
// downlink nearly every frame, hears whoever is talking, never itself, and the call arrives.
func TestEndToEnd(t *testing.T) {
	for _, loss := range []int{0, 10} {
		eng := engine.New(opus.Config{})
		srv, err := New("127.0.0.1:0", eng)
		if err != nil {
			t.Fatal(err)
		}
		srv.Logf = t.Logf
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan error, 1)
		go func() { done <- srv.Run(ctx) }()
		rep, err := sim.Run(ctx, sim.Config{Server: srv.Addr().String(), NetID: 7, Cell: 1, Packs: 4,
			Frames: 400, Tick: 4 * time.Millisecond, TalkFrames: 100, LossPct: loss, Seed: 1})
		cancel()
		<-done
		st := srv.Status()
		eng.Close()
		if len(st.Bases) != 1 || st.Bases[0].NetID != 7 || len(st.Packs) != 4 || st.Packs[0].Battery != 90 ||
			st.Packs[3].Levels != [4]uint8{10, 10, 10, 10} || st.Packs[2].UID != "02:00:00:00:01:03" || st.MixMs <= 0 {
			t.Errorf("status %+v", st)
		}
		if err != nil {
			t.Fatal(err)
		}
		t.Logf("loss %d %%:\n%v", loss, rep)
		for _, p := range rep.Packs {
			if p.Downlinks < rep.Frames*95/100 {
				t.Errorf("loss %d: pack %d got %d downlinks of %d", loss, p.ID, p.Downlinks, rep.Frames)
			}
			if p.HeardItself != 0 {
				t.Errorf("loss %d: pack %d heard itself %d times", loss, p.ID, p.HeardItself)
			}
			// Losing 10 % of the talker's uplinks costs some frames beyond what Opus fills in.
			if want := p.OthersTalking * (90 - loss) / 100; p.HeardOthers < want {
				t.Errorf("loss %d: pack %d heard others %d of %d", loss, p.ID, p.HeardOthers, p.OthersTalking)
			}
		}
		// Pack 1 calls on key 1, whose channel every pack listens to.
		for _, p := range rep.Packs[1:] {
			if p.Calls == 0 {
				t.Errorf("loss %d: pack %d never saw the call", loss, p.ID)
			}
		}
		if loss == 0 && rep.Packs[0].Calls != 0 {
			t.Error("the caller saw its own call")
		}
	}
}

// A name and key profile set while the show runs: in force at once, the name reaches the
// base, and both are back after a restart.
func TestConfigure(t *testing.T) {
	path := filepath.Join(t.TempDir(), "packs.json")
	eng := engine.New(opus.Config{})
	defer eng.Close()
	srv, err := New("127.0.0.1:0", eng)
	if err != nil {
		t.Fatal(err)
	}
	srv.Logf, srv.ConfigPath = t.Logf, path
	if err := srv.LoadConfig(); err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan error, 1)
	go func() { done <- srv.Run(ctx) }()
	simDone := make(chan sim.Report, 1)
	go func() {
		rep, err := sim.Run(ctx, sim.Config{Server: srv.Addr().String(), NetID: 7, Cell: 1, Packs: 3, Frames: 500,
			Tick: 4 * time.Millisecond, Seed: 2})
		if err != nil {
			t.Error(err)
		}
		simDone <- rep
	}()
	time.Sleep(400 * time.Millisecond) // the roster has arrived
	keys := engine.DefaultProfile
	keys[0].Channel = 9
	if err := srv.Configure("02:00:00:00:01:02", PackConfig{Name: "DSM", Profile: keys}); err != nil {
		t.Fatal(err)
	}
	if err := srv.Configure("02:00:00:00:01:03", PackConfig{Name: "far too long a name"}); err == nil {
		t.Error("a 19-character name was taken")
	}
	time.Sleep(400 * time.Millisecond)
	st := srv.Status()
	var p2 PackStatus
	for _, p := range st.Packs {
		if p.Pack.ID == 2 {
			p2 = p
		}
	}
	if p2.Name != "DSM" || p2.Profile[0].Channel != 9 {
		t.Errorf("pack 2 in the status: name %q, key 1 on channel %d", p2.Name, p2.Profile[0].Channel+1)
	}
	rep := <-simDone
	cancel()
	<-done
	if rep.Packs[1].Name != "DSM" || rep.Packs[0].Name != "" {
		t.Errorf("names at the base: %q, %q", rep.Packs[0].Name, rep.Packs[1].Name)
	}
	// Keys too: pack 2's as set, the others the default they are mixed by.
	if !rep.Packs[1].Configured || rep.Packs[1].Keys != [protocol.NumKeys]protocol.KeyProfile(keys) {
		t.Errorf("pack 2's keys at the base: %v (configured %v), want %v", rep.Packs[1].Keys, rep.Packs[1].Configured, keys)
	}
	if !rep.Packs[0].Configured || rep.Packs[0].Keys != protocol.DefaultKeyProfile {
		t.Errorf("pack 1's keys at the base: %v, want the default", rep.Packs[0].Keys)
	}
	again, _ := New("127.0.0.1:0", eng)
	again.ConfigPath = path
	if err := again.LoadConfig(); err != nil || again.config["02:00:00:00:01:02"].Name != "DSM" ||
		again.config["02:00:00:00:01:02"].Profile[0].Channel != 9 {
		t.Errorf("after a restart: %v %+v", err, again.config)
	}
	again.conn.Close()
}

// A damaged settings file never stops the server: the packs that read cleanly are kept and
// stored again, the file is moved aside whole, and a file that is not JSON at all leaves none.
func TestDamagedConfig(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "packs.json")
	for _, c := range []struct {
		file string
		keep []string
	}{
		{`{"02:00:00:00:01:01": {"name": "DSM"}, "02:00:00:00:01:02": {"name": "far too long a name"}}`,
			[]string{"02:00:00:00:01:01"}},
		{`{"02:00:00:00:01:01": {"name": "DSM"`, nil},
		{`{"02:00:00:00:01:01": {"keys": [{"Channel": 16}]}}`, nil},
	} {
		os.RemoveAll(dir)
		os.MkdirAll(dir, 0o755)
		if err := os.WriteFile(path, []byte(c.file), 0o644); err != nil {
			t.Fatal(err)
		}
		s := &Server{ConfigPath: path}
		if err := s.LoadConfig(); err == nil {
			t.Errorf("%s: no error", c.file)
		} else {
			t.Log(err)
		}
		if len(s.config) != len(c.keep) {
			t.Errorf("%s: kept %v", c.file, s.config)
		}
		for _, uid := range c.keep {
			if _, ok := s.config[uid]; !ok {
				t.Errorf("%s: lost %s", c.file, uid)
			}
		}
		aside, _ := filepath.Glob(path + ".bad-*")
		if len(aside) != 1 {
			t.Fatalf("%s: moved aside as %v", c.file, aside)
		}
		if b, _ := os.ReadFile(aside[0]); string(b) != c.file {
			t.Errorf("%s: the file aside holds %q", c.file, b)
		}
		again := &Server{ConfigPath: path}
		if err := again.LoadConfig(); err != nil || len(again.config) != len(c.keep) {
			t.Errorf("%s: after a restart: %v %v", c.file, err, again.config)
		}
	}
}
