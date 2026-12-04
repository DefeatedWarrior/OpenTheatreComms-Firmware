// Command otc-server is the mixer server: it mixes for every base that sends it frames
// (docs/OPERATING.md, "Mixer server").
//
//	go run ./cmd/otc-server -listen :4950
package main

import (
	"context"
	"flag"
	"log"
	"net/http"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"

	"opentheatrecomms/server/engine"
	"opentheatrecomms/server/opus"
	"opentheatrecomms/server/serve"
	"opentheatrecomms/server/web"
)

func main() {
	listen := flag.String("listen", ":4950", "UDP address the bases send to")
	deadline := flag.Duration("deadline", 6*time.Millisecond, "longest wait for every base's frame")
	stats := flag.Duration("stats", 10*time.Second, "log each pack's loss this often (0 never)")
	page := flag.String("http", ":8080", "address of the web page (empty: none)")
	config := flag.String("config", "packs.json", "file for pack names and key profiles")
	flag.Parse()
	log.SetFlags(log.LstdFlags | log.Lmicroseconds)

	eng := engine.New(opus.Config{})
	defer eng.Close()
	srv, err := serve.New(*listen, eng)
	if err != nil {
		log.Fatal(err)
	}
	srv.Deadline, srv.StatsEvery, srv.ConfigPath = *deadline, *stats, *config
	if err := srv.LoadConfig(); err != nil {
		log.Printf("pack settings: %v", err) // the show goes on: packs not read mix by the defaults
	}
	log.Printf("otc-server: listening on %v (Opus %s)", srv.Addr(), opus.Version())
	if *page != "" {
		go func() {
			host := *page
			if strings.HasPrefix(host, ":") {
				host = "localhost" + host
			}
			log.Printf("web page on http://%s", host)
			if err := http.ListenAndServe(*page, web.Handler(srv)); err != nil {
				log.Printf("web page: %v", err)
			}
		}()
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM) // Ctrl-C; kill, systemd
	defer stop()
	if err := srv.Run(ctx); err != nil {
		log.Fatal(err)
	}
}
