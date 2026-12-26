# ENet 1.3.18 with IPv6

This tree adapts the address and socket changes from [ENet PR 287](https://github.com/lsalzman/enet/pull/287)
at [992a6e2](https://github.com/lsalzman/enet/tree/992a6e2c04dcce58390f5ff59afae094fe8a7d6a),
based on [PR 109](https://github.com/lsalzman/enet/pull/109). PR 287 is MIT licensed, under the same
terms as ENet; see [LICENSE](LICENSE) for the MIT terms and notices. The public address layout and
function signatures change. Rebuild all callers.
The protocol header, packet serialization, reliability and timeout events stay on the vendored version.

Local changes relative to PR 287

- Share sockaddr conversion across Winsock 2.2 and Unix. Use aligned storage, initialize both
  getsockname lengths, set Apple address lengths and handle IPv6 words in host order.
- Use system inet_pton, inet_ntop and resolver APIs. The PR's separate text parser is excluded.
  Numeric parsing leaves the port alone. DNS respects the requested family and ANY uses OS order.
- Correct wildcard and IPv6 loopback tests. Host equality ignores the port. Endpoint equality includes it.
- Bind a dual host with ENET_ADDRESS_TYPE_ANY and an IPv6 bind address. If clearing IPV6_V6ONLY
  fails, creation fails so the caller can explicitly fall back. Convert IPv4 destinations
  with enet_address_convert_ipv6 on dual sockets. Use enet_address_unmap_ipv4 for single-family selection.
  Scoped link-local IPv6 addresses are outside this API.

Run the standalone session test from the repository root with a single-config generator.

```
cmake -S tests/net_loopback -B build-loopback -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-loopback --config RelWithDebInfo -j6
ctest --test-dir build-loopback -C RelWithDebInfo --output-on-failure
```
