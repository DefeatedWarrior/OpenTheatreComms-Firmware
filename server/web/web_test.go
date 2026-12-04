package web

import (
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"opentheatrecomms/server/engine"
	"opentheatrecomms/server/serve"
)

func TestPageAndStatus(t *testing.T) {
	snap := serve.Snapshot{Time: time.Now(), Frame: 500,
		Bases: []serve.BaseStatus{{Cell: 1, NetID: 7, Addr: "10.0.0.2:4950", Frames: 500}},
		Packs: []serve.PackStatus{{UID: "84:c7:bb:60:07:4c", Stats: engine.Stats{Pack: engine.PackKey{Cell: 1, ID: 3},
			Heard: 490, Missing: 10, Battery: 64, RSSI: -71, Keys: 0x2, Levels: [4]uint8{10, 12, 0, 15}, Peak: 9000,
			LastHeard: 500}}}}
	ts := httptest.NewServer(Handler(func() serve.Snapshot { return snap }))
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
