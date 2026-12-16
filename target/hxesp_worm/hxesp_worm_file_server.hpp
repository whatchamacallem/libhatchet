#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The TFTP server of the store's files. Level 2. RFC 1350 in `octet` mode,
// with the options of RFC 2347: blksize (RFC 2348) up to what fits the
// tunnel's MTU, windowsize (RFC 7440) up to HXESP_WORM_FILE_SERVER_WINDOW_MAX,
// and tsize (RFC 2349) on a write, which the store checks against its room
// before it takes the name. A client that sends no option gets 512 byte
// blocks, one at a time. The server serves one transfer at a time, answers
// from port 69, and sends and takes packets only through the tunnel. The block
// after 65535 is 0, so a file's size is limited by the card alone.
//
// The card is read and written on a task of its own, in chunks of many
// sectors, through a ring of bytes that lwIP's thread fills or empties a block
// at a time. A write's bytes are hashed for its commit record on a second task
// below the card task's priority, as they come, so the hash takes the time the
// card task spends waiting on the card's transfers rather than adding to it. A
// write's window is acknowledged once the ring has room for the next window
// after both tasks have taken their bytes, so their pace sets the client's.
// The last, short block of a write is acknowledged only after the store has
// committed the file, so its ACK confirms the commit, and a failure is an
// ERROR in its place. The same client gets the same answer again for that
// block until the next write request.
//
// A receiver that gets a block past a lost one acknowledges the last block it
// has in order, once, and the sender goes on from there. A sender that hears
// nothing sends its window again. In a write the server has no timer of its
// own: it says its "once" again at most once a tick, so a client whose copy was
// lost hears it again when it sends its window again, and it answers a block it
// already has with the same ACK, unless that block comes within a tick of an
// ACK, which it crossed. Repeating an ACK for blocks that crossed it would make
// the client send each later window twice (RFC 1123's sorcerer's apprentice).
// The server sends a window of a read again after
// HXESP_WORM_FILE_SERVER_RETRY_MS, and takes a repeated ACK as nothing. A transfer that
// hears nothing from its client for HXESP_WORM_FILE_SERVER_IDLE_MS is closed,
// and a write closed that way stays on the card uncommitted.
//
// The ERROR codes:
//   0 "busy"                 a request while another transfer is open
//   0 "write failed"         the card failed during a write or its commit
//   0 "read failed"          the card failed during a read
//   1 "file not found"       a read of a name that does not open
//   2 "access violation"     a write the store refuses: a name that is not an
//                            upload's, an archive not right after its
//                            manifest, a store that takes no writes, or a card
//                            that failed to create the file
//   3 "disk full"            a write whose tsize does not fit, or that reaches
//                            the reserve or the largest file
//   4 "illegal operation"    a request that does not parse or is not `octet`,
//                            or a block larger than the transfer's
//   5 "unknown transfer ID"  DATA or ACK of no transfer
//   6 "file exists"          a write of a name that is taken

#include "hxesp_worm_store.hpp"
#include "hxesp_worm_tunnel.hpp"

#if !defined HXESP_WORM_FILE_SERVER_WINDOW_MAX
// The most blocks a window may have.
#define HXESP_WORM_FILE_SERVER_WINDOW_MAX 16u
#endif

#if !defined HXESP_WORM_FILE_SERVER_RETRY_MS
// How long a read's window waits for its ACK before it is sent again.
#define HXESP_WORM_FILE_SERVER_RETRY_MS 500u
#endif

#if !defined HXESP_WORM_FILE_SERVER_IDLE_MS
// How long a transfer may hear nothing from its client.
#define HXESP_WORM_FILE_SERVER_IDLE_MS 10000u
#endif

// Called once on lwIP's thread after the tunnel is started and the store has
// checked its records. The store is used on the server's card task from then
// on, and a write's hash also on its hash task. Its summary may still be read
// on any task.
hxattr_nodiscard bool hxesp_worm_file_server_start(const hxesp_worm_tunnel& tunnel_,
	hxesp_worm_store& store_);
