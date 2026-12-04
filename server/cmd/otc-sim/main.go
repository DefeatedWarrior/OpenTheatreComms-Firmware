// Command otc-sim is a base station with simulated packs, for trying the server without
// boards: each pack talks a tone in turn and the report says who heard what.
//
//	go run ./cmd/otc-sim -server 127.0.0.1:4950 -packs 6 -seconds 20 -loss 5
package main

import (
	"context"
	"flag"
	"fmt"
	"log"
	"os"
	"os/signal"
	"time"

	"opentheatrecomms/server/sim"
)

func main() {
	server := flag.String("server", "127.0.0.1:4950", "the server's UDP address")
	packs := flag.Int("packs", 4, "simulated packs, 1..12")
	seconds := flag.Int("seconds", 10, "how long to run")
	loss := flag.Int("loss", 0, "uplinks lost on purpose, %")
	cell := flag.Int("cell", 1, "cell ID")
	netID := flag.Int("net", 1, "network ID")
	flag.Parse()
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()
	rep, err := sim.Run(ctx, sim.Config{Server: *server, NetID: uint16(*netID), Cell: uint8(*cell), Packs: *packs,
		Frames: *seconds * 50, Tick: 20 * time.Millisecond, LossPct: *loss, Seed: time.Now().UnixNano()})
	if err != nil {
		log.Fatal(err)
	}
	fmt.Print(rep)
}
