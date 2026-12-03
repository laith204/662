-- OZ tree version-4 payload dissector, for IEEE802_15_4SendReceive (37 bytes).
-- Use this instead of tools/oz_tree.lua (version 1); install only one of them.
-- Install in Wireshark's personal Lua plugins directory and restart/reload.
-- Uses the existing application PAN 0x1234. This does not capture packets.
local oz = Proto("oztree", "OZ Data Collection Tree")
local names = {
    [1]="PROBE", [2]="HEARTBEAT", [3]="JOIN_REQ", [4]="JOIN_RESP",
    [5]="JOIN_ACK", [6]="DATA", [7]="NETID_REQ", [8]="NETID_RESP"
}
local statuses = {
    [0]="OK", [1]="Address exhausted", [2]="Invalid parent"
}
local f = {
    signature=ProtoField.string("oztree.signature", "Signature"),
    version=ProtoField.uint8("oztree.version", "Version", base.DEC),
    kind=ProtoField.uint8("oztree.type", "Message type", base.DEC, names),
    source=ProtoField.uint16("oztree.source", "Original source", base.HEX),
    destination=ProtoField.uint16("oztree.destination", "Final destination", base.HEX),
    parent=ProtoField.uint16("oztree.parent", "Parent", base.HEX),
    assigned=ProtoField.uint16("oztree.assigned", "Assigned address", base.HEX),
    hop=ProtoField.uint8("oztree.hop", "Origin hop count", base.DEC),
    ttl=ProtoField.uint8("oztree.ttl", "Remaining hops", base.DEC),
    sequence=ProtoField.uint16("oztree.sequence", "Message/data sequence", base.DEC),
    transaction=ProtoField.uint16("oztree.transaction", "Join transaction", base.DEC),
    value=ProtoField.uint16("oztree.value", "Sensor value / network ID", base.DEC),
    uid=ProtoField.uint64("oztree.uid", "Device UID", base.HEX),
    session=ProtoField.uint32("oztree.session", "Device boot session", base.HEX),
    tx_dbm=ProtoField.int8("oztree.tx_dbm", "Sent at transmit power (dBm)", base.DEC),
    status=ProtoField.uint8("oztree.status", "Status", base.DEC, statuses),
    flags=ProtoField.uint8("oztree.flags", "Flags: RSSI=1 ADV=2", base.HEX),
    rssi=ProtoField.int16("oztree.link_rssi", "Probe RSSI measured by the parent (dBm)", base.DEC),
}
oz.fields = f

local function address(value)
    return string.format("%u:%u", math.floor(value / 256), value % 256)
end

function oz.dissector(buffer, pinfo, tree)
    if buffer:len() ~= 37 or buffer(0,2):string() ~= "OZ" or
       buffer(2,1):uint() ~= 4 then
        return 0
    end
    local kind = buffer(3,1):uint()
    pinfo.cols.protocol = "OZ Tree"
    pinfo.cols.info = string.format("%s %s -> %s seq=%u txn=%u",
        names[kind] or "UNKNOWN", address(buffer(4,2):le_uint()),
        address(buffer(6,2):le_uint()), buffer(14,2):le_uint(),
        buffer(16,2):le_uint())
    local subtree = tree:add(oz, buffer(0,37))
    subtree:add(f.signature, buffer(0,2))
    subtree:add(f.version, buffer(2,1))
    subtree:add(f.kind, buffer(3,1))
    subtree:add_le(f.source, buffer(4,2))
    subtree:add_le(f.destination, buffer(6,2))
    subtree:add_le(f.parent, buffer(8,2))
    subtree:add_le(f.assigned, buffer(10,2))
    subtree:add(f.hop, buffer(12,1))
    subtree:add(f.ttl, buffer(13,1))
    subtree:add_le(f.sequence, buffer(14,2))
    subtree:add_le(f.transaction, buffer(16,2))
    subtree:add_le(f.value, buffer(18,2))
    subtree:add_le(f.uid, buffer(20,8))
    subtree:add_le(f.session, buffer(28,4))
    subtree:add(f.tx_dbm, buffer(32,1))
    subtree:add(f.status, buffer(33,1))
    subtree:add(f.flags, buffer(34,1))
    subtree:add_le(f.rssi, buffer(35,2))
    return 37
end

DissectorTable.get("wpan.panid"):add(0x1234, oz)
