#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The TFTP server of the store's files. Level 2. It serves one transfer at a
// time in `octet` mode. A write commits only when its last, short block has
// come. It sends and takes packets only through the tunnel.

#include "hxesp_worm_store.hpp"
#include "hxesp_worm_tunnel.hpp"

// Called once on lwIP's thread after the tunnel is started and the store has
// checked its records. The server uses `store_` on lwIP's thread.
hxattr_nodiscard bool hxesp_worm_file_server_start(const hxesp_worm_tunnel& tunnel_,
	hxesp_worm_store& store_);
