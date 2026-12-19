#pragma once

// Installs the Ethernet receive handler.
//
// Receive context: drivers hand frames to NetIfReceive() from NetIfPoll(),
// which only the devpoll task calls. All protocol input therefore runs in task
// context on that task; the frame buffer is valid only during the call, so a
// protocol that wants to keep data (e.g. a UDP socket queue) copies it.
// Anything that blocks (ARP resolution, waiting for replies) must run in other
// tasks and never from the receive path.
void InitializeNet();
