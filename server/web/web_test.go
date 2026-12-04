package web

import (
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"opentheatrecomms/server/engine"
	"opentheatrecomms/server/serve"
)

type fake struct {
	snap serve.Snapshot
	uid  string
	cfg  serve.PackConfig
}

func (f *fake) Status() serve.Snapshot { return f.snap }
func (f *fake) Configure(uid string, c serve.PackConfig) error {
	if err := c.Check(); err != nil {
		return err
	}
	if uid == "busy" {
		return errors.New("server busy")
	}
	f.uid, f.cfg = uid, c
	return nil
}

func TestPageAndStatus(t *testing.T) {
	snap := serve.Snapshot{Time: time.Now(), Frame: 500,
		Bases: []serve.BaseStatus{{Cell: 1, NetID: 7, Addr: "10.0.0.2:4950", Frames: 500}},
		Packs: []serve.PackStatus{{UID: "84:c7:bb:60:07:4c", Stats: engine.Stats{Pack: engine.PackKey{Cell: 1, ID: 3},
			Heard: 490, Missing: 10, Battery: 64, RSSI: -71, Keys: 0x2, Levels: [4]uint8{10, 12, 0, 15}, Peak: 9000,
			LastHeard: 500}}}}
	ts := httptest.NewServer(Handler(&fake{snap: snap}))
	defer ts.Close()

	r, err := http.Get(ts.URL + "/")
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(r.Body)
	r.Body.Close()
	if r.StatusCode != 200 || !strings.Contains(string(body), "<title>OpenTheatreComms</title>") {
		t.Fatalf("page: %d", r.StatusCode)
	}

	r, err = http.Get(ts.URL + "/api/status")
	if err != nil {
		t.Fatal(err)
	}
	defer r.Body.Close()
	var got struct {
		Frame uint32
		Packs []struct {
			Pack   struct{ Cell, ID int }
			Levels []int // an array, not base64
			Keys   int
			UID    string
		}
	}
	if err := json.NewDecoder(r.Body).Decode(&got); err != nil {
		t.Fatal(err)
	}
	if got.Frame != 500 || len(got.Packs) != 1 || got.Packs[0].Pack.ID != 3 || got.Packs[0].Keys != 2 ||
		len(got.Packs[0].Levels) != 4 || got.Packs[0].Levels[3] != 15 || got.Packs[0].UID != "84:c7:bb:60:07:4c" {
		t.Fatalf("status %+v", got)
	}
	if r, _ := http.Get(ts.URL + "/nothing"); r.StatusCode != 404 {
		t.Errorf("unknown path: %d", r.StatusCode)
	}
}

func TestSetPack(t *testing.T) {
	f := &fake{}
	ts := httptest.NewServer(Handler(f))
	defer ts.Close()
	post := func(body string) (int, string) {
		r, err := http.Post(ts.URL+"/api/pack", "application/json", strings.NewReader(body))
		if err != nil {
			t.Fatal(err)
		}
		defer r.Body.Close()
		b, _ := io.ReadAll(r.Body)
		return r.StatusCode, string(b)
	}
	code, _ := post(`{"uid":"84:c7:bb:60:07:4c","name":"DSM","keys":[{"Channel":9,"Talk":true,"Listen":true},` +
		`{"Channel":1,"Talk":false,"Listen":true},{"Channel":2,"Talk":true,"Listen":true},{"Channel":3,"Talk":true,"Listen":false}]}`)
	if code != http.StatusNoContent || f.uid != "84:c7:bb:60:07:4c" || f.cfg.Name != "DSM" ||
		f.cfg.Profile[0].Channel != 9 || f.cfg.Profile[1].Talk || f.cfg.Profile[3].Listen {
		t.Fatalf("%d %q %+v", code, f.uid, f.cfg)
	}
	for _, bad := range []string{`{"name":"x"}`, `not json`, `{"uid":"a","name":"x","extra":1}`,
		`{"uid":"a","name":"thirteen char"}`, `{"uid":"a","keys":[{"Channel":16}]}`, `{"uid":"busy"}`} {
		if code, msg := post(bad); code != http.StatusBadRequest {
			t.Errorf("%s: %d %s", bad, code, msg)
		}
	}
}
