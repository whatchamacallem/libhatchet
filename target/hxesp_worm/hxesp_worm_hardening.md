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

- `hxesp_worm_store` only creates files with `O_CREAT | O_EXCL`, creates
  folders and reads files. It has no delete, rename, truncate, append or seek.
  A name that exists is refused before any byte of it changes.
- A transfer that does not finish, or whose write fails, is left on the card
  under its name, uncommitted, and the name stays taken. The old file server
  deleted partial uploads, which was a delete path reachable from the network.
- A finished transfer is committed by creating a second file, a commit record
  `+00000001`, `+00000002` and so on, in folders of 1000 (`+00000/`,
  `+00001/`). Each holds the file's name, size and SHA-256 and a chain value
  that hashes the previous record's chain with this record. The format is in
  `hxesp_worm_store.hpp`.
- At start the store finds the last record by searching for the highest that
  exists, and checks that the two after it do not, which finds a deleted first
  record and most gaps. The last record must rebuild byte for byte from the
  chain of the one before it, the files of both must open, and an archive must
  follow its manifest. Any fault leaves the store read only until the card is
  examined on a PC. Reads still work.
- The full check of every record and file is the verifier's, against a chain
  kept off the card. The chain has no key, so anyone who can write the card
  can write a new chain that checks; only a chain held elsewhere proves
  anything. Checking every record on the device took about 130 card reads per
  record, some 20 minutes per 10000 uploads, for no protection the verifier
  does not give.
- Free space less `HXESP_WORM_STORE_RESERVE_BYTES` (1 MiB) bounds each write,
  so the records always have room.
- The LCD shows the record count, the first 4 bytes of the chain, and green or
  red for writable or read only. The TAP report has the full chain and how
  long the start took.

### Uploads are a manifest and an archive

Every upload is two files named by the Unix time of the upload in 8 uppercase
hexadecimal digits, which keeps each name 8.3:

    69A1B2C3.TXT   the manifest, a JSON listing of the archive, sent first
    69A1B2C3.TXZ   the archive, sent next

Both go side by side in the folder of their month in UTC, such as `202612/`,
which the device makes for the first upload of a month. The device reads
neither file. It checks only names:

- the name's form, uppercase only, as FAT folds case;
- that the name is free, like every file;
- that an archive is the very next upload after the manifest of its name.

A refused name, an archive out of order or a full card gets a TFTP error on the
write request. Any free time is taken, earlier ones too, so a peer that uploads
at time 0xFFFFFFFF blocks nothing.

The manifest is JSON in a `.TXT`, so it opens as text anywhere.
`hxesp_worm_pack.py` makes both files and describes the manifest: the archive's
size and SHA-256 and one entry per member with its path, type, size, mode,
modification time and link target. A client reads the records from
`+00000001` on for every upload's name, then fetches only the manifests to
show what each archive holds. Everything in a manifest is the client's claim.
`hxesp_worm_verify.py --listings` checks each against its archive on a PC.

Decoding archives on the device was measured and turned down. XZ Embedded with
a 64 KiB dictionary limit needs about 95 KB of RAM and puts the xz and tar
parsers in what an authenticated peer reaches. Tar has no index, so listing an
archive later means decoding all of it. The measurements are kept below.

### The link boundary

hxesp_sdk is the factory app and the only code that holds the card driver.
`hxesp_sdk_card.hpp` gives clients mount, create new, create folder, open to
read and free space, with names restricted to `[A-Za-z0-9._+-]` and at most one
`/`, no part starting with `.`. There is no listing, delete or rename.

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
  hxesp_sdk. hxesp_sdk takes a name with at most one folder, each part not
  starting with `.`, and creates a folder only in the root.

## Tests

`target/hxesp_worm/test/test_store.sh` (POSIX sh) builds the store, SHA-256 and
the host side of `hxesp_sdk_card.cpp` with g++ and clang++, with ASan and UBSan
where available, and runs 17 tests on a directory standing in for the card. The
tests set the free space the store sees, so other writers to the host's disk do
not change them:

- SHA-256 against the FIPS 180-4 examples and one million `a` in uneven parts.
- The card's name rule agrees with a second implementation on every name of up
  to 4 characters from `a . / \ + : space 0x80` and on 200000 random names.
- Uploads of 0, 1, 511, 512, 513, 1536 and 70000 bytes read back the same, with
  both files in `202512/`, and the manifest comes back as sent. A restart finds
  the same count and chain.
- Month folders at 1970-01, 2000-02-29 and 03-01, 2025-12, 2026-01, 2100-02-28
  and 03-01 (2100 is not a leap year) and 0xFFFFFFFF in 2106-02 each hold the
  manifest and the archive, and the root holds neither. A time already taken is
  refused.
- 501 uploads put record 1000 in the second record folder, and deleting it is
  found at start.
- Order: an archive with no manifest, an archive of another time, and the
  archive of a manifest that a later manifest passed are refused. An earlier
  time is taken, in its own month. A restart after a manifest takes its
  archive, and one after an archive takes none.
- The store reads neither file: empty, `not json`, `{`, binary and 3 MiB
  manifests are committed, each followed by its archive.
- Overwriting an upload or a record is refused and changes nothing. Records
  can be read and never written.
- 25 invalid upload names and 14 invalid card names, such as `../x`, `a//b`,
  `a/b/c`, `a/.b`, lowercase hex, `.MAN` and 33 characters, are refused.
  `mkdir` takes no `/` and fails on a name that exists.
- An aborted manifest or archive leaves its partial file, takes its name and
  adds no record.
- A write past the reserve fails after exactly the room there was, and a
  transfer that then reports it finished is not committed.
- Each of 14 changes makes the start fail and the store read only: a changed
  byte, newline or chain in the last two records, a truncated, emptied or
  deleted record among them, a deleted first record, the last archive or its
  manifest deleted, a last manifest deleted before its archive came, a record
  after a gap, a last record rewritten to name another file, and a last
  record of an archive that does not follow its manifest even with a chain that
  checks.
- Changes before the last two records, and changed bytes in any file, the last
  two included, are not found at start, and the store still refuses to write
  over their names. Deleting the last record is not found on the device either.
  The verifier finds all of them.

Removing from the store the order check, the reserve, or any of the start's
checks that both files are there and that an archive follows its manifest
fails at least one of these tests.

`hxesp_worm_verify.py` checks a copy of the card, or the device over TFTP. The
script checks that it refuses a changed archive, an appended manifest byte, a
deleted first record, a deleted middle record given the earlier chain, and an
unknown chain. Then two uploads made by `hxesp_worm_pack.py`, one of a folder
with a symbolic link, a UTF-8 name and a name that is not UTF-8, go through the
store, land side by side in `202609/` and pass `--listings`. A manifest that
lists a file its archive does not hold, and one that names another archive, are
each committed by the store and pass the plain check, and `--listings` refuses
both.

`target/test_esp.sh` uploads each test size as a JSON manifest and an archive
and reads both back, then checks on hardware that a put over an existing
archive or over `+00000001` changes nothing, that an archive with no manifest
is refused, and that 1, 2 and 3 byte datagrams to port 69 leave the server
serving, then runs the verifier over TFTP with the chain saved by the previous
run. It has not been run, because the board could not be reached from the
container that made these changes. The firmware builds with ESP-IDF v6.1.1 with
no warnings: hxesp_worm is 50948 bytes and hxesp_boot 3944 of its 8192. Their
images call `__stack_chk_fail` from 683 places in hxesp_sdk, 77 in hxesp_worm
and 8 in hxesp_boot, which all use hxesp_sdk's guard, set at random at start.

The link boundary was checked by linking hxesp_worm with an extra object that
calls `remove`, `unlink`, `open`, `rename`, `truncate`, `lseek`, `f_unlink`,
`sdmmc_write_sectors` and `esp_vfs_fat_sdcard_format`: the link fails with an
undefined reference to each. The client linker script provides the 124
symbols of `hxesp_sdk_exports.txt`, and none of them deletes, renames, opens a
path or reaches the SD driver.

An existing build folder keeps its `sdkconfig`, which takes no new default, so
one made before `CONFIG_COMPILER_STACK_CHECK_MODE_STRONG` was added builds
without canaries until `build/esp32c6` is deleted.

## Too many uploads

ESP-IDF v6.1.1's FatFs, with its configuration from this sdkconfig, was built
on a PC against an 8 GiB FAT32 image with 32 KiB clusters and filled with the
store's pattern. Sector reads are counted. Each read over SDSPI is estimated at
0.5 to 1 ms, which needs measuring on the board. The TAP report gives the
start's time.

With everything in one folder, as before:

| Uploads in one folder | Sector reads per upload | Sector reads for a full start | Start at 0.5 ms a read |
| --- | --- | --- | --- |
| 100 | 99 | 1965 | 1 s |
| 1000 | 957 | 188770 | 94 s |
| 5000 | 4779 | 4714500 | 39 min |
| 20000 | 19103 | 75420000 | 10 h |

With month folders and records in folders of 1000, where an upload is a
manifest and an archive:

| Uploads | Uploads a month | Reads to create one file and its record | Reads to open every record and file | Reads for the start by search |
| --- | --- | --- | --- | --- |
| 5000 | 100 | 93 | 325188 | |
| 5000 | 1000 | 327 | 1300155 | |
| 5000 | 5000 | 703 | 3381733 | |
| 1000 | 1000 | | | 969 |
| 10000 | 1000 | | | 958 |
| 50000 | 1000 | 293 | 13280547 | 1491 |

What is fixed and what is left:

- **A folder fills.** FAT32 allows 65536 entries in a folder, and an 8.3 name
  takes one. An upload is two files, so a month holds 32767 uploads, one every
  82 seconds all month.
  Past that the month's uploads are refused and the store stays writable for
  the next month. A record folder holds 1000 records, 2 entries each.
- **Each lookup reads its folder from the start,** so an upload costs reads in
  proportion to the uploads already in its month, about 0.3 s for both files
  at 1000 a month. The start is now a search, about 1500 reads, under a second,
  at 50000 uploads.
- **The card fills.** That is the nature of a WORM store. The reserve keeps the
  records consistent and the store refuses writes once it is reached. A peer
  with valid keys can fill it on purpose. A rate limit on the device, which has
  its own uptime clock, would slow that, for example a number of uploads and
  bytes per hour. It costs nothing for a backup that sends one archive per run.
  It is not built yet.
- **The time is the client's word.** The device has no trusted clock, and takes
  any time no file has, so it orders nothing by time. A peer with keys can take
  times a client would use, and the client takes the next free one. A peer can
  fill a month's folder, and a client can still use a time in another month.
- **Large files.** FAT32 limits a file to 4 GiB less a byte, and exFAT is off in
  this ESP-IDF's FatFs. TFTP's block number is 16 bits, so a file over 32 MiB
  depends on the client and lwIP both rolling over at 65535. lwIP does, and
  tftp-hpa is expected to, which is untested. TFTP sends 512 bytes per round
  trip, so a large archive takes hours over Wi-Fi. RFC 2348 `blksize` and RFC
  7440 `windowsize` would help, with a patched server and Adrian's client.

## Decoding archives on the device, measured

The first proposal had the device list each archive's contents as a folder.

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

Adrian chose to keep decoding off the device and to have the client send a
manifest with each archive, as described under "Uploads are a manifest and an
archive". An earlier version had the device read the manifest's first line and
refuse an archive of another size or SHA-256. That put a parser in what a peer
reaches and made start hash the last manifest, for a check the verifier makes
anyway, so the device now reads neither file.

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
- **No rate limit,** and a month's 32767 uploads, as in "Too many uploads".
- **Records before the last two** are checked by the verifier, not at start.
