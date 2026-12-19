#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""ScummVM's save files of Sam & Max, read-only.

    python tools/scummvm_save.py FILE...           what each save is (version, room, name)
    python tools/scummvm_save.py dump FILE [--all] the whole state, field by field
    python tools/scummvm_save.py raw FILE OUT      the serializer's bytes (after the header,
                                                   the thumbnail and the info section), ungzipped:
                                                   what scumm_pc --scummvm-save reads

Only version 124 (ScummVM 2026, the oracle's) is read in full.  The layout (ScummVM
engines/scumm/saveload.cpp ScummEngine::saveLoadWithSerializer for a v6 game, with SAMNMAX.000's
MAXS: 400 variables, 512 bit variables, 189 local objects, 15 verbs, 1100 global objects, 30
actors, 80 script slots):
  gzip > 'SCVM' header (LE32 size, LE32 version, 32 bytes of name) > 'THMB' block > 'INFO'
  section > the serializer: the engine's fields, the actors, the sound, the script slots, the
  local objects, the verbs, the nest, the sentences, the string slots, the colour cycles, the
  scale slots, the resources (type, index, LE32 size, bytes; inventory and new names add their
  number), the owner and state tables, the shadow palette, the palette manipulation (if on),
  the classes, the variables, the bit variables, the locked resources, the audio CD's status,
  the sound engine's block (BE32 size: iMUSE), the charset renderer.
The dump ends with the position against the file's end: 0 left means every field was read.
"""
import gzip
import struct
import sys

NUM_SCRIPT_SLOT = 80
MAX_NESTING = 40                 # kMaxScriptNestingHE, saved from version 120
NUM_ACTORS = 30
NUM_VARS, NUM_BITVARS, NUM_LOCAL_OBJECTS, NUM_VERBS, NUM_GLOBAL_OBJECTS = 400, 512, 189, 15, 1100
RES_NAMES = {1: 'Room', 2: 'Script', 3: 'Costume', 4: 'Sound', 5: 'Inventory', 6: 'Charset',
             7: 'String', 8: 'Verb', 9: 'ActorName', 10: 'Buffer', 11: 'ScaleTable', 12: 'Temp',
             13: 'FlObject', 14: 'Matrix', 15: 'Box', 16: 'ObjectName', 17: 'RoomScripts',
             18: 'RoomImage', 19: 'Image', 20: 'Talkie', 21: 'SpoolBuffer'}


def payload(path):
    """(version, name, the serializer's bytes)"""
    d = gzip.decompress(open(path, 'rb').read())
    if d[0:4] != b'SCVM':
        raise SystemExit(f'{path}: not a ScummVM save')
    ver = struct.unpack('<I', d[8:12])[0]
    name = d[12:44].split(b'\0')[0].decode('latin-1')
    p = 44
    if d[p:p + 4] != b'THMB':
        raise SystemExit(f'{path}: no thumbnail')
    p += struct.unpack('>I', d[p + 4:p + 8])[0]
    if d[p:p + 4] != b'INFO':
        raise SystemExit(f'{path}: no info section')
    p += struct.unpack('>I', d[p + 8:p + 12])[0]
    return ver, name, d[p:]


class R:
    def __init__(self, b):
        self.b, self.p = b, 0
        self.out = []

    def take(self, fmt):
        v = struct.unpack_from('<' + fmt if fmt[0] not in '<>' else fmt, self.b, self.p)
        self.p += struct.calcsize('<' + fmt if fmt[0] not in '<>' else fmt)
        return v if len(v) > 1 else v[0]

    def u8(self): return self.take('B')
    def s8(self): return self.take('b')
    def u16(self): return self.take('H')
    def s16(self): return self.take('h')
    def u32(self): return self.take('I')
    def s32(self): return self.take('i')

    def bytes(self, n):
        v = self.b[self.p:self.p + n]
        self.p += n
        return v

    def arr(self, fmt, n):
        return list(self.take(f'{n}{fmt}')) if n > 1 else [self.take(fmt)]


def parse(b):
    r = R(b)
    s = {}
    s['md5'] = r.bytes(16).hex()
    s['curPalIndex'], s['currentRoom'], s['roomResource'], s['numObjectsInRoom'], s['currentScript'] = \
        r.u8(), r.u8(), r.u8(), r.u8(), r.u8()
    s['localvar'] = [r.arr('i', 26) for _ in range(NUM_SCRIPT_SLOT)]
    s['resourceMapper'] = r.bytes(128)
    s['charsetColorMap'] = r.bytes(16)
    s['charsetData'] = [r.bytes(16) for _ in range(23)]
    s['camera'] = dict(zip(('dest.x', 'dest.y', 'cur.x', 'cur.y', 'last.x', 'last.y', 'accel.x', 'accel.y'),
                           r.arr('h', 8)))
    s['screenStartStrip'], s['screenEndStrip'] = r.s16(), r.s16()
    s['camera'].update(mode=r.u8(), follows=r.u8(), leftTrigger=r.s16(), rightTrigger=r.s16(),
                       movingToActor=r.u16())
    s['cameraIsFrozen'], s['useMacScreenCorrectHeight'] = r.u8(), r.u8()
    s['actorToPrintStrFor'], s['charsetColor'] = r.u8(), r.u8()
    s['charsetBufPos'] = r.s16()
    s['haveMsg'], s['haveActorSpeechMsg'], s['useTalkAnims'] = r.u8(), r.u8(), r.u8()
    s['talkDelay'], s['defaultTextSpeed'] = r.s16(), r.s16()
    s['sentenceNum'] = r.u8()
    s['cutSceneStackPointer'] = r.u8()
    s['cutScenePtr'] = r.arr('I', 5)
    s['cutSceneScript'] = list(r.bytes(5))
    s['cutSceneData'] = r.arr('h', 5)
    s['cutSceneScriptIndex'] = r.s16()
    s['numNestedScripts'], s['userPut'] = r.u8(), r.u8()
    s['userState'] = r.u16()
    s['cursor.state'], s['currentCursor'] = r.u8(), r.u8()
    s['grabbedCursor'] = r.bytes(8192)
    s['cursor'] = dict(zip(('width', 'height', 'hotspotX', 'hotspotY'), r.arr('h', 4)))
    s['cursor'].update(animate=r.u8(), animateIndex=r.u8())
    s['mouse'] = (r.s16(), r.s16())
    s['colorUsedByCycle'] = r.bytes(256)
    s['doEffect'], s['switchRoomEffect'], s['newEffect'], s['switchRoomEffect2'], s['bgNeedsRedraw'] = \
        r.u8(), r.u8(), r.u8(), r.u8(), r.u8()
    s['palManipStart'], s['palManipEnd'] = r.u8(), r.u8()
    s['palManipCounter'] = r.u16()
    s['gfxUsageBits'] = r.arr('I', 3 * 410)
    s['currentPalette'] = r.bytes(768)
    s['darkenPalette'] = r.bytes(768)
    s['charsetBuffer'] = r.bytes(256)
    s['egoPositioned'], s['screenEffectFlag'] = r.u8(), r.u8()
    s['shakeEnabled'] = r.u8()
    s['shakeFrame'] = r.u32()
    s['keepText'] = r.u8()
    s['screenB'], s['screenH'] = r.u16(), r.u16()
    s['NESCostumeSet'] = r.u16()
    s['actors'] = [actor(r) for _ in range(NUM_ACTORS)]
    s['sound'] = dict(currentCDSound=r.s16(), currentMusic=r.s16())
    s['slots'] = [dict(offs=r.u32(), delay=r.s32(), number=r.u16(), delayFrameCount=r.u16(),
                       status=r.u8(), where=r.u8(), freezeResistant=r.u8(), recursive=r.u8(),
                       freezeCount=r.u8(), didexec=r.u8(), cutsceneOverride=r.u8(), cycle=r.u8())
                  for _ in range(NUM_SCRIPT_SLOT)]
    s['objs'] = [dict(OBIMoffset=r.u32(), OBCDoffset=r.u32(), walk_x=r.u16(), walk_y=r.u16(),
                      obj_nr=r.u16(), x_pos=r.s16(), y_pos=r.s16(), width=r.u16(), height=r.u16(),
                      actordir=r.u8(), parentstate=r.u8(), parent=r.u8(), state=r.u8(),
                      fl_object_index=r.u8(), flags=r.u8())
                 for _ in range(NUM_LOCAL_OBJECTS)]
    s['verbs'] = [dict(curRect=r.arr('h', 4), oldRect=r.arr('h', 4), verbid=r.s16(), color=r.u8(),
                       hicolor=r.u8(), dimcolor=r.u8(), bkcolor=r.u8(), type=r.u8(),
                       charset_nr=r.u8(), curmode=r.u8(), saveid=r.u8(), key=r.u8(), center=r.u8(),
                       prep=r.u8(), imgindex=r.u16())
                  for _ in range(NUM_VERBS)]
    s['nest'] = [dict(number=r.u16(), where=r.u8(), slot=r.u8()) for _ in range(MAX_NESTING)]
    s['sentence'] = [dict(verb=r.u8(), preposition=r.u8(), objectA=r.u16(), objectB=r.u16(),
                          freezeCount=r.u8()) for _ in range(6)]
    s['string'] = [string_tab(r) for _ in range(6)]
    s['colorCycle'] = [dict(delay=r.u16(), counter=r.u16(), flags=r.u16(), start=r.u8(), end=r.u8())
                       for _ in range(16)]
    s['scaleSlots'] = [r.arr('H', 6) for _ in range(20)]
    res = []
    while True:
        typ = r.u16()
        if typ == 0xFFFF:
            break
        while True:
            idx = r.u16()
            if idx == 0xFFFF:
                break
            e = dict(type=RES_NAMES.get(typ, typ), idx=idx)
            if typ != 4:                    # rtSound: only its number (ensureResourceLoaded)
                n = r.u32()
                e['data'] = r.bytes(n)
                if typ == 5:
                    e['inventory'] = r.u16()
                if typ == 16:
                    e['newName'] = r.u16()
            res.append(e)
    s['resources'] = res
    s['objectOwnerTable'] = r.bytes(NUM_GLOBAL_OBJECTS)
    s['objectStateTable'] = r.bytes(NUM_GLOBAL_OBJECTS)
    s['shadowPalette'] = r.bytes(256)
    if s['palManipCounter']:
        s['palManipPalette'] = r.bytes(0x300)
        s['palManipIntermediatePal'] = r.bytes(0x600)
    s['classData'] = r.arr('I', NUM_GLOBAL_OBJECTS)
    s['scummVars'] = r.arr('i', NUM_VARS)
    s['bitVars'] = r.bytes(NUM_BITVARS // 8)
    locked = []
    while True:
        t = r.u8()
        if t == 0xFF:
            break
        locked.append((RES_NAMES.get(t, t), r.u16()))
    s['locked'] = locked
    s['audioCD'] = r.arr('i', 5)
    n = r.take('>i')
    s['soundBlock'] = r.bytes(n)
    s['charset'] = dict(curId=r.s32(), color=r.u8())
    return s, r.p, len(b)


def actor(r):
    a = dict(pos=(r.s16(), r.s16()), heOffs=(r.s16(), r.s16()), top=r.s16(), bottom=r.s16(),
             elevation=r.s16(), width=r.u16(), facing=r.u16(), costume=r.u16(), room=r.u8(),
             talkColor=r.u8(), talkFrequency=r.s16(), talkPan=r.s16(), talkVolume=r.s16(),
             boxscale=r.u16(), scalex=r.u8(), scaley=r.u8(), charset=r.u8())
    a['sound'] = r.arr('H', 32)
    a['animVariable'] = r.arr('H', 27)
    a.update(targetFacing=r.u16(), moving=r.u8(), ignoreBoxes=r.u8(), forceClip=r.u8(),
             initFrame=r.u8(), walkFrame=r.u8(), standFrame=r.u8(), talkStartFrame=r.u8(),
             talkStopFrame=r.u8(), speedx=r.u16(), speedy=r.u16(), animCounter=r.u16(),
             soundCounter=r.u8(), drawToBackBuf=r.u8(), flip=r.u8(), heSkipLimbs=r.u8())
    a['palette'] = r.arr('H', 256)
    a.update(shadowMode=r.u8(), visible=r.u8(), frame=r.u8(), animSpeed=r.u8(), animProgress=r.u8(),
             walkbox=r.u8(), needRedraw=r.u8(), needBgReset=r.u8(), costumeNeedsInit=r.u8(),
             heCondMask=r.u32(), hePaletteNum=r.u32(), heShadow=r.u32(), talkPosY=r.s16(),
             talkPosX=r.s16(), ignoreTurns=r.u8(), layer=r.s32(), talkScript=r.u16(),
             walkScript=r.u16())
    a['walkdata'] = dict(dest=(r.s16(), r.s16()), destbox=r.u8(), destdir=r.u16(), curbox=r.u8(),
                         cur=(r.s16(), r.s16()), next=(r.s16(), r.s16()), deltaXFactor=r.s32(),
                         deltaYFactor=r.s32(), xfrac=r.u16(), yfrac=r.u16(), facing=r.s16(),
                         point3=(r.u16(), r.u16()))
    a['cost'] = dict(animType=list(r.bytes(16)), stopped=r.u16(), curpos=r.arr('H', 16),
                     start=r.arr('H', 16), end=r.arr('H', 16), frame=r.arr('H', 16),
                     heJumpOffsetTable=r.arr('H', 16), heJumpCountTable=r.arr('H', 16),
                     heCondMaskTable=r.arr('I', 16))
    return a


def string_tab(r):
    k = ('xpos', 'd.xpos', 'ypos', 'd.ypos', 'right', 'd.right')
    t = dict(zip(k, r.arr('h', 6)))
    t.update(zip(('color', 'd.color', 'charset', 'd.charset'), r.arr('b', 4)))
    t.update(zip(('center', 'd.center', 'overhead', 'd.overhead', 'no_talk_anim', 'd.no_talk_anim',
                  'wrapping', 'd.wrapping'), r.arr('B', 8)))
    return t


def short(v):
    if isinstance(v, (bytes, bytearray)):
        return f'<{len(v)} bytes>'
    if isinstance(v, list) and len(v) > 12:
        nz = sum(1 for x in v if x)
        return f'[{len(v)} values, {nz} non-zero]'
    return v


def main():
    a = sys.argv[1:]
    if not a:
        raise SystemExit(__doc__)
    if a[0] == 'raw':
        ver, name, b = payload(a[1])
        if ver != 124:
            raise SystemExit(f'{a[1]}: version {ver}, only 124 is read')
        open(a[2], 'wb').write(b)
        print(f'{a[1]} -> {a[2]}: {len(b)} bytes, "{name}"')
        return
    if a[0] == 'dump':
        ver, name, b = payload(a[1])
        if ver != 124:
            raise SystemExit(f'{a[1]}: version {ver}, only 124 is read')
        s, end, size = parse(b)
        full = '--all' in a
        for k, v in s.items():
            if k == 'actors':
                for i, ac in enumerate(v):
                    if ac['room'] or ac['costume'] or full:
                        print(f'actor {i}: room {ac["room"]} pos {ac["pos"]} costume {ac["costume"]} '
                              f'box {ac["walkbox"]} scale {ac["scalex"]} visible {ac["visible"]} '
                              f'moving {ac["moving"]} facing {ac["facing"]}')
            elif k == 'slots':
                for i, ss in enumerate(v):
                    if ss['status'] or full:
                        print(f'slot {i}: script {ss["number"]} where {ss["where"]} status '
                              f'{ss["status"]} offs {ss["offs"]:#x} delay {ss["delay"]}')
            elif k == 'objs':
                print(f'objs: {sum(1 for o in v if o["obj_nr"])} in use')
            elif k == 'resources':
                from collections import Counter
                c = Counter(e['type'] for e in v)
                print('resources:', dict(c))
                for e in v:
                    if e['type'] in ('Inventory', 'FlObject', 'ObjectName', 'Verb', 'ActorName') or full:
                        print(f'  {e["type"]} {e["idx"]}: {len(e.get("data", b""))} bytes'
                              + (f' inv {e["inventory"]}' if 'inventory' in e else '')
                              + (f' name of {e["newName"]}' if 'newName' in e else ''))
            elif k in ('verbs', 'nest', 'string', 'colorCycle', 'scaleSlots', 'localvar',
                       'charsetData', 'sentence') and not full:
                continue
            else:
                print(f'{k}: {short(v)}')
        print(f'read {end} of {size} bytes ({size - end} left)')
        return
    for path in a:
        ver, name, b = payload(path)
        room = b[17]
        print(f'{path}: version {ver}, md5 {b[:16].hex()[:8]}, room {room}, "{name}"')


if __name__ == '__main__':
    main()
