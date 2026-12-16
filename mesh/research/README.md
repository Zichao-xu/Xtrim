# Offline allocation and defensive review

No code in this directory is loaded by Mesh or included in the Linux
archive. The gateway check creates its own empty network namespace.

## Allocation replay

Run `python3 research/allocation.py` to reproduce [4,000 synthetic
trials](synthetic.txt). The comparison unit is a match in an abstract
allocation sequence. It cannot establish a connection, simulate timing,
account for filtering or demonstrate additional direct AXIS sessions.

| Study | Comparison | Finding |
|---|---|---|
| Prediction | Repeat the observed step only after two equal changes | Perfect on the sequential fixture, one match in 1,000 shared trials and none on independent random assignments. |
| Multiple candidates | Fixed allowance of eight abstract choices per participant | 255 matches beyond stable reuse in the shared fixture. No additional random matches. |
| Birthday collisions | Independent sets of eight labels per participant, scored separately | Three additional intersections in 1,000 random trials. An intersection says nothing about bidirectional delivery. |
| Carrier allocation | Grouped replay of anonymous observations | No carrier observations were supplied. Synthetic shared allocation is a negative control for overconfident extrapolation. |

The stable baseline matches all 1,000 stable trials. Extra counts exclude
baseline matches and overlap across models. Network packets and bytes
sent by this program are both zero. A live comparison still needs
authorized networks, actual incremental sessions, costs and repeated
trials. Keep all four items open. To replay existing sanitized measurements
pass `--observations file.csv`. Each row has an anonymous alphanumeric group
and four consecutive normalized allocation labels in 0 through 64511.
Avoid host identities, subscriber identifiers and real endpoint records.

## Defensive review

### ICMP and pwnat

The [historical pwnat project](https://github.com/samyk/pwnat) depends
on particular handling of ICMP and address translation. [RFC 5508](https://www.rfc-editor.org/rfc/rfc5508.html)
describes state checks and translation of errors. Device policy and
mapping state vary. Compatibility with a specific router is unknown.
Do not infer peer identity from control messages. Preserve legitimate
network error reporting and reject unsolicited forwarding. The lab policy
keeps local ICMP separate from forwarded traffic. Mesh uses no raw ICMP
signalling or pwnat provider.

### Protocol helpers

SIP, H.323 and FTP helpers can authorize secondary flows through related
state. Exposure depends on helper assignment and the forwarding policy.
See the [Red Hat firewall guide](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/9/pdf/configuring_firewalls_and_packet_filters/red_hat_enterprise_linux-9-configuring_firewalls_and_packet_filters-en-us.pdf)
and the [Armis review](https://www.armis.com/research/nat-slipstreaming-v2-0/).
Mesh requires none of these helpers. Keep unused helpers disabled, scope
necessary assignments to trusted services and review permitted related
traffic. Lab kernel configuration offered all three as modules. The
fixture assigned none. Module availability alone cannot establish exposure.

### NAT Slipstreaming

This class involves browser-originated traffic and application gateways,
including SIP and H.323. Browser restrictions and gateway controls are
independent mitigations. [Mozilla's change record](https://bugzilla.mozilla.org/show_bug.cgi?id=1674735)
documents an early restriction. [PAN-SA-2021-0002](https://security.paloaltonetworks.com/PAN-SA-2021-0002)
distinguishes product status from mitigation options and identifies
historical browser fixes including Firefox 85. Keep supported clients
updated and check relevant vendor advisories. The lab confirmed absence
of helper rules and active expectations. No production browser or
appliance was inspected. No exploit traffic was generated.

### Netfilter expectations

An expectation describes a related flow that may arrive later.
[Linux 5.19 documentation](https://www.kernel.org/doc/html/v5.19/networking/nf_conntrack-sysctl.html)
describes the older automatic assignment setting. Check the
[current interface](https://docs.kernel.org/networking/nf_conntrack-sysctl.html)
and actual policy on each kernel. An absent switch is inconclusive alone.

Run `sudo sh research/check-gateway.sh` in a disposable Linux guest with
nftables, conntrack-tools and unshare. The isolated kernel 7.0.0-48-generic
check found input and forward default drop, no explicit helper or
expectation rules, no legacy assignment switch and zero live expectations.
This is a fixture snapshot. It does not certify the host or any router.
