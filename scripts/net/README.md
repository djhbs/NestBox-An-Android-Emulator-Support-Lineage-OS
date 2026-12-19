# Guest DNS fix (China-friendly resolvers)

Wayondroid's `libvine_helper.so` hardcodes the guest Ethernet fallback DNS to
`8.8.8.8` / `1.1.1.1`. On networks where those resolvers are slow or unreachable
(e.g. mainland China) every cold DNS lookup in the guest stalls ~1-2 s before
falling back, which makes apps feel like the network is slow even though
bandwidth is fine.

`patch_helper_dns.py` retargets the helper's DNS string references to
`223.5.5.5` (AliDNS) and `119.29.29.29` (DNSPod). The `.rodata` section is packed,
so space for the longer strings is reclaimed by shortening the 142-byte
ROM_INTEGRATION error message that lives on the same 4 KiB page; the three
`8.8.8.8` and two `1.1.1.1` ADRP+ADD reference pairs are re-encoded to point at
the new strings. No section sizes, offsets or relocations change.

Usage (after `scripts/fetch_engines.py`, on the extracted engine library):

    python3 scripts/net/patch_helper_dns.py <path>/libvine_helper.so

Then rebuild/repack the NestBox APK so the patched library is shipped.
Verified on Redmi K80 Pro / HyperOS 4, Machine 1 (Android 13 WayDroid):
`dumpsys ethernet` reports `DNS servers: [ 223.5.5.5 119.29.29.29 ]` and cold
lookups drop from ~1-2 s to ~20 ms.
