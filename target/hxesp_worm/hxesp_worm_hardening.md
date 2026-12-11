# hxesp_worm hardening

hxesp_worm keeps files that ransomware, or a rogue AI with a PC's credentials,
should not be able to destroy. This is what it defends, how, what was tested
and what is still open.

## What is defended

The files already committed to the TF card, against anything that reaches the
device over the network, including a peer holding valid WireGuard and signing
keys. Such a peer can add files, fill the card and read files. It cannot change
or delete a committed file, and a host that kept an earlier chain value can
prove that nothing it committed to was changed.

Physical access to the card or the USB port is out of scope, apart from being
detected afterwards.

## Design

### The device has no way to delete

- `hxesp_worm_store` only creates files with `O_CREAT | O_EXCL` and reads them.
  It has no delete, rename, truncate, append or seek. A name that exists is
  refused before any byte of it changes.
- A transfer that does not finish, or whose write fails, is left on the card
  under its name, uncommitted, and the name stays taken. The old file server
  deleted partial uploads, which was a delete path reachable from the network.
- A finished transfer is committed by creating a second file, a commit record
  `+00000001`, `+00000002` and so on. Each holds the file's name, size and
  SHA-256 and a chain value that hashes the previous record's chain with this
  record. The format is in `hxesp_worm_store.hpp`.
- At start the store reads every record, rebuilds each line byte for byte,
  checks the chain and checks that each named file opens. It also looks one
  record past the end for a gap. Any fault leaves the store read only until the
  card is examined on a PC. Reads still work.
- Free space less `HXESP_WORM_STORE_RESERVE_BYTES` (1 MiB) bounds each write,
  so the records always have room.
- The LCD shows the record count, the first 4 bytes of the chain, and green or
  red for writable or read only. The TAP report has the full chain.

### The link boundary

hxesp_sdk is the factory app and the only code that holds the card driver.
`hxesp_sdk_card.hpp` gives clients mount, create new, open to read and free
space, with names restricted to `[A-Za-z0-9._+-]`, not starting with `.`.

`hxesp_sdk_exports.py` now provides a client only the symbols listed in
`hxesp_sdk_exports.txt`, and a client links with unresolved symbols as errors.
Before, every global symbol of hxesp_sdk was provided and unresolved symbols
were ignored, so the list kept symbols alive but limited nothing, and ld without
`--gc-sections` left a call to a missing symbol jumping to address 0 with no
symbol left for the check to see. `open`, `lseek`, `remove`,
`esp_vfs_fat_sdspi_mount` and every `sdspi_host_*` function were removed from
the list. Raw sector access was reachable through the latter.

This bounds what compiled client code can do. It is not a boundary against an
attacker who gets code execution in the client, which shares the address space
and privilege of hxesp_sdk and could call any address or drive the SPI bus
directly. `CONFIG_ESP_SYSTEM_MEMPROT` is off because clients run from data RAM,
so there is no W^X.

### Memory safety

- `CONFIG_COMPILER_STACK_CHECK_MODE_STRONG` puts a canary in hxesp_sdk and both
  clients, which inherit ESP-IDF's compile options. hxesp_worm has 73 checks,
  in functions that include `tftp_recv` and the WireGuard handshake, cookie
  and replay functions. hxesp_boot grew from 3652 to 3944 bytes of its
  8192.
- lwIP's `tftp_recv` reads the opcode and block number before checking the
  datagram's length. The file server drops datagrams shorter than 4 bytes
  before lwIP parses them.
- TFTP requires octet mode, and file names are checked by both the store and
  hxesp_sdk.

## Tests

`target/hxesp_worm/test/test_store.sh` (POSIX sh) builds the store, SHA-256 and
the host side of `hxesp_sdk_card.cpp` with g++ and clang++, with ASan and UBSan
where available, and runs them on a directory standing in for the card:

- SHA-256 against the FIPS 180-4 examples and one million `a` in uneven parts.
- Write and read back sizes 0, 1, 511, 512, 513, 1536 and 70000. A restart
  finds the same count and chain.
- Overwriting a file or a record is refused and changes nothing. Records can
  be read and never written.
- 17 invalid names, including `../x`, `a/b`, `.x`, `x.`, `+1` and 21
  characters, are refused for reading and writing.
- An aborted write leaves its partial file, takes its name and adds no record.
- A write past the reserve fails, and a transfer that then reports it finished
  is not committed.
- Each of these makes the start fail and the store read only: a changed byte in
  a record, a changed newline, a truncated record, an emptied record, a deleted
  middle record, a deleted first record, a deleted file, and a record rewritten
  to name another file.
- Deleting the last record is not detected on the device, as nothing left on
  the card shows it. The verifier sees it when given the earlier chain.

`hxesp_worm_verify.py` checks a copy of the card, or the device over TFTP. The
script also checks that it refuses a changed file, an appended byte, a deleted
first record, a deleted last record given the earlier chain, and an unknown
chain.

`target/test_esp.sh` now also checks on hardware that a put over an existing
file or over `+00000001` changes nothing, then runs the verifier over TFTP with
the chain saved by the previous run. It has not been run, because no board is
attached here. The firmware builds with ESP-IDF v6.1.1.

The link boundary was checked by adding a client source that calls `remove`,
`open` and `unlink`: the link fails with an undefined reference to each.

## Too many uploads

ESP-IDF v6.1.1's FatFs, with its configuration from this sdkconfig, was built
on a PC against an 8 GiB FAT32 image with 32 KiB clusters and filled with the
store's pattern. Sector reads are counted. Each read over SDSPI is estimated at
0.5 to 1 ms, which needs measuring on the board. The store's start now reports
how long it took in the TAP report.

| Uploads in one directory | Sector reads per upload | Sector reads for the start | Start at 0.5 ms a read |
| --- | --- | --- | --- |
| 100 | 99 | 1965 | 1 s |
| 1000 | 957 | 188770 | 94 s |
| 5000 | 4779 | 4714500 | 39 min |
| 20000 | 19103 | 75420000 | 10 h |

- **The directory fills.** FAT32 allows 65536 entries in a directory. A name
  that is not 8.3 takes 2 or 3 entries. The current names fill the root at
  21845 uploads. Decimal timestamp names such as `1797000000.txz` fill it at
  13107, and their creates cost 2.5 times as many reads, because FatFs searches
  for a free short name. Names that are 8.3, such as `69A1B2C3.TXZ` with a
  record `00000001.HXR`, reach 32768 uploads at the lowest cost.
- **Every lookup reads the directory from its start,** so each upload costs
  time in proportion to the uploads before it, and the start, which opens every
  record and file, costs time in proportion to its square.
- **The fix is directories.** One directory for every 1024 uploads, or one per
  month of a timestamp name, keeps each lookup to about 1000 reads, removes the
  entry limit, and lets the start check the last directory and the one record
  before it. The verifier still checks everything. This needs a create-only
  `mkdir` in hxesp_sdk and longer TFTP names (lwIP's `TFTP_MAX_FILENAME_LEN`).
- **The card fills.** That is the nature of a WORM store. The reserve keeps the
  records consistent and the store refuses writes once it is reached. A peer
  with valid keys can fill it on purpose. A rate limit on the device, which
  has its own uptime clock, would slow that, for example a number of uploads
  and bytes per hour. It costs nothing for a backup that sends one archive per
  run.
- **Large files.** FAT32 limits a file to 4 GiB less a byte, and exFAT is off in
  this ESP-IDF's FatFs. TFTP's block number is 16 bits, so a file over 32 MiB
  depends on the client and lwIP both rolling over at 65535. lwIP does, and
  tftp-hpa is expected to, which is untested. TFTP sends 512 bytes per round
  trip, so a large archive takes hours over Wi-Fi. RFC 2348 `blksize` and RFC
  7440 `windowsize` would help, with a patched server and Adrian's client.

## Timestamp-named .txz uploads

The proposal: every upload is a `.txz` named by the Unix time of the transfer,
and the device lists each archive's contents as a directory.

Measured with XZ Embedded (tukaani-project/xz-embedded at 52f2742) fed 512 bytes
at a time, as TFTP delivers them, with a tar header parser, on 14 MB of source
and random data:

- Code: 6.5 KB of RISC-V text plus 3 KB of CRC tables at `-Os`, or 6.1 KB with
  CRC64 off.
- RAM: 29.7 KB of decoder state plus the stream's dictionary, which the
  decoder must hold even when the output is thrown away. 95 KB in all at a
  64 KiB dictionary, 292 KB at 256 KiB, 8.4 MB at `xz -6`'s default 8 MiB.
  `xz` and `tar -J` default to 8 MiB, so archives must be made with a small
  dictionary, for example `xz --lzma2=preset=6,dict=64KiB`. The decoder
  refuses a larger one with `XZ_MEMLIMIT_ERROR` before using it.
- Size: on the text alone, a 64 KiB dictionary gives 1065520 bytes against
  887696 at 8 MiB, 20% more, and gzip -9 gives 1244855.
- Speed: 155 to 175 MB/s on the PC. Allowing 30 to 60 times less on a 160 MHz
  RISC-V core still leaves it far faster than TFTP, so decoding while
  receiving costs little.
- Corruption is caught by the stream's check only at its end, after the
  entries were already listed. An index is only trustworthy after
  `XZ_STREAM_END`.

Tar has no central index, so listing an archive afterwards means decoding all of
it, minutes for a large archive bounded by the card's read speed. On-device
listing is only practical if the device parses each archive while it arrives
and writes an index file, committed by the same record.

Decision, for Adrian:

1. **Recommended now.** Accept timestamp-named uploads, with the time in 8
   hexadecimal digits so the name is 8.3 (`69A1B2C3.TXZ`). The device checks
   the name's format, that its time is later than the last committed one, and
   the six byte xz magic, and stores the bytes unparsed. Listing an archive is
   done on the PC, by the verifier or the client. This keeps the attack surface
   where it is, fewer and larger files ease every limit above, and a later time
   than the last commit stops back-dated inserts. A peer with keys could
   commit a time far in the future and block later uploads, which is no worse
   than filling the card. The time is the client's word, as the device has no
   trusted clock.
2. **Possible later.** Decode during upload with XZ Embedded and a 64 KiB
   dictionary limit, and commit an index. It adds the xz and tar parsers to
   what an authenticated peer reaches, and about 95 KB of RAM. The `# free
   heap` line of a hardware run says whether that fits.
3. **Not recommended.** Decoding an archive whenever it is listed.

## Still open

- **hxesp_boot loads unsigned images over USB,** checked by CRC32 alone. Signing
  them adds nothing while the USB Serial/JTAG can reflash the chip and Secure
  Boot is off. The real fix is Secure Boot v2, flash encryption and disabling
  USB JTAG, which are eFuse settings that cannot be undone. They are left to
  Adrian.
- **Re-key lockout.** Whoever holds the host's signing key can change the
  preshared key and lock the PC out until the device restarts.
- **Confidentiality.** Files are stored in clear on the card, and any peer in
  the tunnel can read any file.
- **wireguard-lwip and lwIP parse untrusted datagrams.** Canaries reduce, and do
  not remove, the risk of a memory error there.
- **Physical access to the card** can change anything. The chain makes it
  detectable when the host kept an earlier chain. A hard guarantee needs a card
  or controller that enforces write once.
- **Scaling** as in "Too many uploads": the directory limit, quadratic start
  time and no rate limit are not fixed yet.
