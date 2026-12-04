package serve

import (
	"context"
	"testing"
	"time"

	"opentheatrecomms/server/engine"
	"opentheatrecomms/server/opus"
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
