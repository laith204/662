-- OZ tree version-5 payload dissector, for IEEE802_15_4SendReceive.
-- Version 5 = 12-byte common header + a body that depends on the type
-- (24 to 31 bytes in total; see src/message.c).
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
    sequence=ProtoField.uint16("oztree.sequence", "Sequence (DATA: sample, HEARTBEAT: own counter)", base.DEC),
    ttl=ProtoField.uint8("oztree.ttl", "Remaining hops", base.DEC),
    tx_dbm=ProtoField.int8("oztree.tx_dbm", "Sent at transmit power (dBm)", base.DEC),
    parent=ProtoField.uint16("oztree.parent", "Parent", base.HEX),
    assigned=ProtoField.uint16("oztree.assigned", "Assigned address", base.HEX),
    hop=ProtoField.uint8("oztree.hop", "Hop count", base.DEC),
    flags=ProtoField.uint8("oztree.flags", "Flags: ACCEPTING=1 CONNECTED=2 PROBE_REPLY=4", base.HEX),
    transaction=ProtoField.uint16("oztree.transaction", "Join transaction", base.DEC),
    value=ProtoField.uint16("oztree.value", "Sensor value", base.DEC),
    uid=ProtoField.uint64("oztree.uid", "Device UID", base.HEX),
    session=ProtoField.uint32("oztree.session", "Device boot session", base.HEX),
    status=ProtoField.uint8("oztree.status", "Status", base.DEC, statuses),
    rssi=ProtoField.int8("oztree.link_rssi", "RSSI measured by the receiver (dBm, 127 = none)", base.DEC),
}
oz.fields = f

-- Body size (after the 12-byte header) for each type.
local body_size = {[1]=12, [2]=10, [3]=15, [4]=19, [5]=15, [6]=19, [7]=15, [8]=19}

local function address(value)
    return string.format("%u:%u", math.floor(value / 256), value % 256)
end

-- uid 8, session 4, transaction 2 (JOIN and NETID types, DATA)
local function identity(subtree, buffer, at)
    subtree:add_le(f.uid, buffer(at,8))
    subtree:add_le(f.session, buffer(at+8,4))
    subtree:add_le(f.transaction, buffer(at+12,2))
end

function oz.dissector(buffer, pinfo, tree)
    if buffer:len() < 12 or buffer(0,2):string() ~= "OZ" or
       buffer(2,1):uint() ~= 5 then
        return 0
    end
    local kind = buffer(3,1):uint()
    local size = body_size[kind]
    if size == nil then
        return 0
    end
    size = size + 12
    if kind == 2 and buffer:len() > 15 and math.floor(buffer(15,1):uint() / 4) % 2 == 1 then
        size = size + 9 -- probe reply: prober uid + probe RSSI
    end
    if buffer:len() ~= size then
        return 0
    end
    pinfo.cols.protocol = "OZ Tree"
    pinfo.cols.info = string.format("%s %s -> %s seq=%u %ddBm",
        names[kind], address(buffer(4,2):le_uint()),
        address(buffer(6,2):le_uint()), buffer(8,2):le_uint(), buffer(11,1):int())
    local subtree = tree:add(oz, buffer(0,size))
    subtree:add(f.signature, buffer(0,2))
    subtree:add(f.version, buffer(2,1))
    subtree:add(f.kind, buffer(3,1))
    subtree:add_le(f.source, buffer(4,2))
    subtree:add_le(f.destination, buffer(6,2))
    subtree:add_le(f.sequence, buffer(8,2))
    subtree:add(f.ttl, buffer(10,1))
    subtree:add(f.tx_dbm, buffer(11,1))
    if kind == 1 then           -- PROBE
        subtree:add_le(f.uid, buffer(12,8))
        subtree:add_le(f.session, buffer(20,4))
    elseif kind == 2 then       -- HEARTBEAT
        subtree:add_le(f.parent, buffer(12,2))
        subtree:add(f.hop, buffer(14,1))
        subtree:add(f.flags, buffer(15,1))
        subtree:add_le(f.session, buffer(16,4))
        subtree:add_le(f.transaction, buffer(20,2))
        if size == 31 then
            subtree:add_le(f.uid, buffer(22,8))
            subtree:add(f.rssi, buffer(30,1))
        end
    elseif kind == 3 or kind == 5 or kind == 7 then -- JOIN_REQ, JOIN_ACK, NETID_REQ
        subtree:add(f.hop, buffer(12,1))
        identity(subtree, buffer, 13)
    elseif kind == 4 or kind == 8 then -- JOIN_RESP, NETID_RESP
        subtree:add_le(f.assigned, buffer(12,2))
        subtree:add(f.hop, buffer(14,1))
        subtree:add(f.status, buffer(15,1))
        subtree:add(f.rssi, buffer(16,1))
        identity(subtree, buffer, 17)
    elseif kind == 6 then       -- DATA
        subtree:add_le(f.parent, buffer(12,2))
        subtree:add(f.hop, buffer(14,1))
        subtree:add_le(f.value, buffer(15,2))
        identity(subtree, buffer, 17)
    end
    return size
end

DissectorTable.get("wpan.panid"):add(0x1234, oz)
