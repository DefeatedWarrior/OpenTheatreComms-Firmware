// Package web is the server's web page: for now the live state of the show (docs/OPERATING.md,
// "Mixer server"): every base, and every pack's talk keys, audio level, listen levels,
// battery, signal and loss, refreshed five times a second. Configuration comes next.
package web

import (
	_ "embed"
	"encoding/json"
	"net/http"

	"opentheatrecomms/server/serve"
)

//go:embed index.html
var page []byte

// Handler serves the page at / and the state as JSON at /api/status.
func Handler(status func() serve.Snapshot) http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /{$}", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Write(page)
	})
	mux.HandleFunc("GET /api/status", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		w.Header().Set("Cache-Control", "no-store")
		json.NewEncoder(w).Encode(status())
	})
	return mux
}
