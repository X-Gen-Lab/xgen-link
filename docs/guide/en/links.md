# CAN, UART and UDP

The binding recovers one bounded record from its peripheral and passes it to an endpoint or router. The application supplies storage, a monotonic clock and a proven residence bound for each direction. After `XLINK_BUSY`, the original ownership and deadline still apply.

| Binding | Record boundary | Handoff |
| --- | --- | --- |
| CAN | A Compact sample occupies one frame. Complete records use the Classic CAN or CAN FD segmentation binding. | The scheduler chooses channels at each available arbitration boundary. The receiver reassembles by channel and binding generation. |
| UART | SLIP escapes wrap the record and its four-byte little-endian CRC32C, with `0xc0` at the end. | The receiver reports the exact consumed byte prefix. On BUSY it retains the record, its ingress anchor and its deadline. |
| UDP | A single datagram carries one record. The configured maximum fits the path MTU. | Linux descriptors preserve datagram boundaries. Empty and truncated datagrams follow a discard path. One bounded record can wait on a busy receiver. |

## UART frame boundaries

The escaped pairs for `0xc0` and `0xdb` are `db dc` and `db dd`. The frame ends in `0xc0`. For an `n`-byte record, the receive scratch holds `n + 4` bytes and transmit capacity is at most `2 × (n + 4) + 1`. The first record octet anchors residence. A verified CRC and a live deadline allow the complete record to reach its consumer. A partially sent expired record drains an abort marker `db c0` before a new record starts.

If a permanent disconnect prevents delivery of the abort marker, fence the old transmit path and reset the peer parser before calling `xlink_uart_tx_discard` to detach the binding. Reinitialize the sender before submitting records on the isolated link.

## UDP and Linux providers

Configure a record limit on each direction. The IPv4 maximum UDP payload is 65,507 bytes. A deployment uses the available path MTU. Linux providers use caller-owned nonblocking descriptors. The UDP socket is connected to its peer and the serial descriptor is configured for the chosen device. Successful socket submission confirms the copy boundary. Messaging feedback determines remote delivery.

[Public C interface](../../zh/api.md) · [CAN port integration](../../zh/porting.md) · [Admission and budgets](../../specification/en/010-qos.md) · [中文](../links.md)
