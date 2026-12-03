-- XGen Link flagship v1. Install as a personal Wireshark Lua plugin.
local protocol = Proto("xlink", "XGen Link")
local kinds = {[1] = "DATA", [2] = "REQUEST", [3] = "RESPONSE", [4] = "EVENT",
               [5] = "STREAM", [6] = "ACK"}
local tlvs = {[1] = "Result", [2] = "Timestamp", [0x81] = "Reference", [0x82] = "Security"}
local f = {
    version = ProtoField.uint8("xlink.version", "Version", base.DEC, nil, 0xf0),
    kind = ProtoField.uint8("xlink.kind", "Kind", base.DEC, kinds, 0x0f),
    priority = ProtoField.uint8("xlink.priority", "Priority", base.DEC, nil, 0x07),
    reliable = ProtoField.bool("xlink.reliable", "Reliable", 8, nil, 0x08),
    secure = ProtoField.bool("xlink.secure", "Secure", 8, nil, 0x10),
    hops = ProtoField.uint8("xlink.hops", "Hop limit", base.DEC),
    hlen = ProtoField.uint8("xlink.header_length", "Header bytes", base.DEC),
    source = ProtoField.uint16("xlink.src", "Source node", base.HEX),
    destination = ProtoField.uint16("xlink.dst", "Destination node", base.HEX),
    port = ProtoField.uint16("xlink.port", "Logical port", base.HEX),
    sequence = ProtoField.uint16("xlink.seq", "Sequence", base.DEC),
    session = ProtoField.uint32("xlink.session", "Session", base.HEX),
    plen = ProtoField.uint16("xlink.payload_length", "Payload bytes", base.DEC),
    extension = ProtoField.bytes("xlink.tlv", "Extension"),
    etype = ProtoField.uint8("xlink.tlv.type", "Type", base.HEX, tlvs),
    elen = ProtoField.uint8("xlink.tlv.length", "Value length", base.DEC),
    ref_session = ProtoField.uint32("xlink.ref.session", "Original session", base.HEX),
    ref_seq = ProtoField.uint16("xlink.ref.seq", "Original sequence", base.DEC),
    key = ProtoField.uint32("xlink.security.key", "Key selector", base.HEX),
    counter = ProtoField.uint64("xlink.security.counter", "Authentication counter", base.DEC),
    payload = ProtoField.bytes("xlink.payload", "Payload"),
    tag = ProtoField.bytes("xlink.tag", "Authentication tag"),
    crc = ProtoField.uint32("xlink.crc", "Canonical CRC-32C", base.HEX),
    crc_good = ProtoField.bool("xlink.crc.good", "CRC-32C verified"),
}
protocol.fields = f
local malformed = ProtoExpert.new("xlink.malformed", "Malformed XGen Link packet",
                                   expert.group.MALFORMED, expert.severity.ERROR)
local bad_crc = ProtoExpert.new("xlink.bad_crc", "CRC-32C mismatch",
                                 expert.group.CHECKSUM, expert.severity.ERROR)
protocol.experts = {malformed, bad_crc}
protocol.prefs.port = Pref.uint("UDP port", 45891, "Dedicated UDP port (0 for Decode As only)")
protocol.prefs.checksum = Pref.bool("Verify CRC-32C", true, "Hop limit is canonicalized to zero")

-- Wireshark releases offer either Lua BitOp/bit32 or Lua integer operators.
local bits = bit32 or bit
local xor, shr
if bits then
    xor, shr = bits.bxor, bits.rshift
else
    xor, shr = assert(load("return function(a,b) return a ~ b end, function(a,b) return a >> b end"))()
end
local function uint32(v) return v % 4294967296 end
local lookup = {}
for i = 0, 255 do
    local v = i
    for _ = 1, 8 do
        v = xor(shr(v, 1), v % 2 == 1 and 0x82f63b78 or 0)
    end
    lookup[i] = uint32(v)
end
local function crc32c(tvb, length)
    local v = 0xffffffff
    for i = 0, length - 1 do
        local byte = i == 2 and 0 or tvb(i, 1):uint()
        v = uint32(xor(shr(v, 8), lookup[xor(v, byte) % 256]))
    end
    return uint32(xor(v, 0xffffffff))
end
local function issue(tree, label) tree:add_proto_expert_info(malformed, label) end

function protocol.dissector(tvb, pinfo, tree)
    local length = tvb:len()
    local item = tree:add(protocol, tvb())
    pinfo.cols.protocol = "XLink"
    if length < 22 then issue(item, "Packet shorter than 22 bytes"); return end
    local type_byte = tvb(0, 1):uint()
    local kind = type_byte % 16
    local hlen = tvb(3, 1):uint()
    local plen = tvb(16, 2):le_uint()
    local flags = tvb(1, 1):uint()
    local secure = math.floor(flags / 16) % 2 == 1
    item:add(f.version, tvb(0, 1)); item:add(f.kind, tvb(0, 1))
    item:add(f.priority, tvb(1, 1)); item:add(f.reliable, tvb(1, 1)); item:add(f.secure, tvb(1, 1))
    item:add(f.hops, tvb(2, 1)); item:add(f.hlen, tvb(3, 1))
    item:add_le(f.source, tvb(4, 2)); item:add_le(f.destination, tvb(6, 2))
    item:add_le(f.port, tvb(8, 2)); item:add_le(f.sequence, tvb(10, 2))
    item:add_le(f.session, tvb(12, 4)); item:add_le(f.plen, tvb(16, 2))
    pinfo.cols.info = string.format("%s %u → %u port 0x%04x seq %u", kinds[kind] or "Unknown",
        tvb(4, 2):le_uint(), tvb(6, 2):le_uint(), tvb(8, 2):le_uint(), tvb(10, 2):le_uint())
    if math.floor(type_byte / 16) ~= 1 or not kinds[kind] or flags >= 32 then
        issue(item, "Unknown version, kind or flags"); return
    end
    if hlen < 18 or hlen + plen + 4 ~= length then issue(item, "Invalid packet boundary"); return end
    local pos = 18
    while pos < hlen do
        if pos + 2 > hlen then issue(item, "Truncated TLV header"); return end
        local key, size = tvb(pos, 1):uint(), tvb(pos + 1, 1):uint()
        if pos + 2 + size > hlen then issue(item, "TLV value crosses header boundary"); return end
        local ext = item:add(f.extension, tvb(pos, size + 2))
        ext:add(f.etype, tvb(pos, 1)); ext:add(f.elen, tvb(pos + 1, 1))
        if key == 0 or (key >= 128 and not tlvs[key]) then issue(ext, "Unrecognized mandatory TLV") end
        if key == 0x81 and size == 6 then
            ext:add_le(f.ref_session, tvb(pos + 2, 4)); ext:add_le(f.ref_seq, tvb(pos + 6, 2))
        elseif key == 0x82 and size == 12 then
            ext:add_le(f.key, tvb(pos + 2, 4)); ext:add_le(f.counter, tvb(pos + 6, 8))
        end
        pos = pos + size + 2
    end
    if secure then
        if plen < 16 then issue(item, "Incomplete authentication tag"); return end
        if plen > 16 then item:add(f.payload, tvb(hlen, plen - 16)) end
        item:add(f.tag, tvb(hlen + plen - 16, 16))
    elseif plen > 0 then
        item:add(f.payload, tvb(hlen, plen))
    end
    item:add_le(f.crc, tvb(length - 4, 4))
    if protocol.prefs.checksum then
        local good = crc32c(tvb, length - 4) == tvb(length - 4, 4):le_uint()
        item:add(f.crc_good, good):set_generated()
        if not good then item:add_proto_expert_info(bad_crc) end
    end
end

local udp = DissectorTable.get("udp.port")
local registered = protocol.prefs.port
if registered > 0 then udp:add(registered, protocol) end
udp:add_for_decode_as(protocol)
function protocol.prefs_changed()
    if registered > 0 then udp:remove(registered, protocol) end
    registered = protocol.prefs.port
    if registered > 0 then udp:add(registered, protocol) end
end
