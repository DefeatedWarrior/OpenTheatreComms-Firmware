// Package web is the server's web page (docs/OPERATING.md, "Mixer server"): the live state of
// the show (every base, and every pack's talk keys, audio level, listen levels, battery,
// signal and loss, refreshed five times a second), and each pack's name and keys to set.
package web

import (
	_ "embed"
	"encoding/json"
	"net/http"

	"opentheatrecomms/server/engine"
	"opentheatrecomms/server/serve"
)

//go:embed index.html
var page []byte

// Backend is what the page reads and changes: a *serve.Server.
type Backend interface {
	Status() serve.Snapshot
	Configure(uid string, c serve.PackConfig) error
}

// packRequest is POST /api/pack's body.
type packRequest struct {
	UID  string         `json:"uid"`
	Name string         `json:"name"`
	Keys engine.Profile `json:"keys"`
}

// Handler serves the page at /, the state as JSON at /api/status, and takes a pack's name and
// keys at POST /api/pack.
func Handler(b Backend) http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /{$}", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Write(page)
	})
	mux.HandleFunc("GET /api/status", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		w.Header().Set("Cache-Control", "no-store")
		json.NewEncoder(w).Encode(b.Status())
	})
	mux.HandleFunc("POST /api/pack", func(w http.ResponseWriter, r *http.Request) {
		var req packRequest
		dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096))
		dec.DisallowUnknownFields()
		if err := dec.Decode(&req); err != nil || req.UID == "" {
			http.Error(w, "expected {uid, name, keys}", http.StatusBadRequest)
			return
		}
		if err := b.Configure(req.UID, serve.PackConfig{Name: req.Name, Profile: req.Keys}); err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
		w.WriteHeader(http.StatusNoContent)
	})
	return mux
}
