// Run only inside lab/wan.py's isolated transit namespace.
package main

import (
	"log"
	"net/http"
	"os"
	"tailscale.com/derp/derpserver"
	"tailscale.com/types/key"
)

func main() {
	s := derpserver.New(key.NewNode(), log.Printf)
	log.Fatal(http.ListenAndServeTLS("192.0.2.1:8443", os.Args[1], os.Args[2], derpserver.Handler(s)))
}
