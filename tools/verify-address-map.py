"""Checks config/tu6/address-map.csv against the two guest images.

  python tools/verify-address-map.py [<base image> <title update 6 image>]

The images are written by crackdown_dump_image (see tools/codegen.ps1 and tools/codegen-tu6.ps1); the defaults are
out/tu6/tu0_image.bin and out/tu6/default_image.bin. Nothing is checked against an image whose SHA-256 is not a pinned
one, so a different update can never be verified against these mappings.

The original base pins cover two forms that differ in ten words of the kernel import records in .rdata: the static
decode of Default.xex (the loader has not run) and the dump_image snapshot of guest memory (the loader has written host
addresses over them). Code, .text, .pdata and all other data are identical. Both builds also have Windows ReXGlue
0.14 snapshot pins.

Function rows must still look like the same function (instruction skeleton similarity not below the row's ratio minus
0.02). Site and return rows and single-build functions with a recorded first instruction must match that word.
"""
import csv
import difflib
import hashlib
import os
import re
import struct
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
MAP = os.path.join(ROOT, 'config', 'tu6', 'address-map.csv')
# ReXGlue 0.14.0 Windows dumps from the supported XEX and XEXP in codegen-inputs.ps1.
# Independently reproduced with the Release and RelWithDebInfo dump targets.
BASE_SHA256 = ('386084f1c85c4521af953d1c82965a7bc8cedd75e687ea8f4c372a38c24fc84c',
               'e2e74dd9905dbbb73e9a6769b78726fba8e8abc508149d51a6c7c983f92575f5',
               '4788d2d74b2f671cc8e1095f5f31f91703aa4a539e5eb91ca754c14793493b11')
TU6_SHA256 = ('77716aa5d73a927dc0e44134020a632871bfbb8339c6ea932c2cd4e24f321f93',
              'c5fa7e119b08981aac05e3cc43779a1b4d1efc49cc132ff6bb6bae20d102e872',)
IMAGE_BASE = 0x82000000


class Image:
    def __init__(self, path, pinned):
        data = open(path, 'rb').read()
        if hashlib.sha256(data).hexdigest() not in pinned:
            raise SystemExit('%s is not a pinned guest image (sha256 %s)' % (path, ' or '.join(pinned)))
        self.data = data

    def word(self, address):
        offset = address - IMAGE_BASE
        return struct.unpack('>I', self.data[offset:offset + 4])[0]

    def function_words(self, start, size):
        return [self.word(start + 4 * i) for i in range(size // 4)]


def skeleton(word):
    op = word >> 26
    if op == 18:
        return (18, word & 3)
    if op == 16:
        return (16, (word >> 16) & 0x3FF, word & 1)
    if op in (14, 15, 7, 8, 10, 11, 12, 13, 24, 25, 26, 27, 28, 29) or 32 <= op <= 55:
        return (op, (word >> 16) & 0x3FF)
    return (op, word & 0x3FFFFFF)


def similarity(base, tu6, row):
    a = [skeleton(w) for w in base.function_words(int(row['tu0'], 16), int(row['tu0_size']))]
    b = [skeleton(w) for w in tu6.function_words(int(row['tu6'], 16), int(row['tu6_size']))]
    return difflib.SequenceMatcher(None, a, b, autojunk=False).ratio()


def check_registration(image, column, records):
    """Check the build-specific immediates masked by skeleton matching."""
    start = int(records["MP16 Mp16Register"][column], 16)
    words = image.function_words(start, 612)

    def address(high, low):
        signed = (words[low] & 65535) - (words[low] & 32768) * 2
        return ((words[high] & 65535) << 16) + signed

    expected = {
        "mp16_streaming": address(3, 7),
        "mp16_skill_defaults": address(126, 129),
        "mp16_register_result": address(147, 149),
        "mp16_skill_virtual": words[136] & 65535,
        "mp16_controller_tracker": words[107] & 65535,
    }
    failures = 0
    for name, actual in expected.items():
        row = records[name]
        if actual != int(row[column], 16 if row['kind'] == 'data' else 10):
            print('MISMATCH %s %s: registration references %08X' % (column, name, actual))
            failures += 1
    probes = {
        "mp16_ai_subject": (0x821A1D10, 0x821B5CC8),
        "mp16_ai_vehicle": (0x821A1E68, 0x821B5E04),
        "mp16_vehicle_seats": (0x821A1E74, 0x821B5E10),
        "mp16_driver_link": (0x821A1E78, 0x821B5E14),
        "mp16_character_visible": (0x822A1450, 0x822CA1D8),
        "mp16_character_model": (0x8229B404, 0x822C4084),
        "mp16_character_actor": (0x822A1C54, 0x822CA9B4),
        "mp16_character_distance": (0x822A149C, 0x822CA224),
        "mp16_character_lod": (0x822A1204, 0x822C9F8C),
    }
    for name, addresses in probes.items():
        pc = addresses[0 if column == "tu0" else 1]
        if (image.word(pc) & 65535) != int(records[name][column]):
            print("MISMATCH %s %s at %08X" % (column, name, pc))
            failures += 1
    getter = int(records["mp16_get_skills"][column], 16)
    offset = int(records["mp16_character_skills"][column])
    # Several unrelated classes have identical two-instruction accessors.
    # Verify the playable character actually dispatches to this one.
    player_table = 0x8208D850 if column == 'tu0' else 0x8208FBE8
    if image.word(player_table + expected['mp16_skill_virtual']) != getter:
        print('MISMATCH %s: playable character skill getter' % column)
        failures += 1
    if image.function_words(getter, 8) != [0x38630000 | offset, 0x4E800020]:
        print('MISMATCH %s: skill getter at %08X' % (column, getter))
        failures += 1
    return failures


def check_spawn(image, column, records):
    def word(name, index):
        return image.word(int(records["MP16 " + name][column], 16) + 4 * index)

    # Follow the native relative bl to the transform helper. Only the
    # surrounding registration and character spawn functions are bound.
    branch = word("controller registration", 44)
    if (branch & 0xFC000003) != 0x48000001:
        print("MISMATCH %s: expected spawn preparation call" % column)
        return 1
    site = int(records["MP16 controller registration"][column], 16) + 44 * 4
    prepare = site + (branch & 0x03FFFFFC) - (branch & 0x02000000) * 2
    high = word("character spawn", 24)
    low = word("character spawn", 25)
    level = ((high & 65535) << 16) + (low & 65535) - (low & 32768) * 2
    high = word("select local camera", 3)
    low = word("select local camera", 5)
    cameras = ((high & 65535) << 16) + (low & 65535) - (low & 32768) * 2
    expected = {
        "mp16_position_agent": [int(records["MP16 character position"][column], 16)],
        "mp16_position_bytes": [1 + ((word("character position", 8) & 65535) +
                                    (word("character position", 12) & 65535) if column == "tu0"
                                    else word("character position", 17) & 65535)],
        "mp16_camera_manager": [cameras],
        "mp16_camera_allocation": [word("make_camera", 9 if column == "tu0" else 12) & 65535],
        "mp16_camera_player_flag": [word("attach camera", 19) & 65535],
        "camera_controller": [word("attach camera", i) & 65535 for i in (22, 43)],
        "mp16_controller_camera": [word("attach camera", 46) & 65535],
        "mp16_camera_active": [word("select local camera", i) & 65535 for i in (17, 21, 37)],
        "mp16_controller_input_enabled": [word("spectator switch", i) & 65535 for i in (15, 22, 23, 44, 49)],
        "mp16_level": [level],
        "mp16_member_name": [word("reset member", 25) & 65535],
        "mp16_controller_preset": [word("controller registration", i) & 65535 for i in (26, 43)],
        "mp16_controller_spawn": [image.word(prepare + 4 * i) & 65535 for i in (34, 57)],
    }
    failures = 0
    for name, values in expected.items():
        row = records[name]
        if any(value != int(row[column], 16 if row["kind"] == "data" else 10) for value in values):
            print("MISMATCH %s %s: spawn references %s" % (column, name, values))
            failures += 1
    return failures


def check_ai(image, column, records):
    def word(name, index):
        return image.word(int(records[name][column], 16) + index * 4)

    def decay_address(upper, lower):
        high = word("MP16 gang decay", upper)
        low = word("MP16 gang decay", lower)
        return ((high & 65535) << 16) + (low & 65535) - (low & 32768) * 2

    def crowd_view(upper, lower):
        def op(i):
            return word("MP16 crowd view pass", i)
        # Manager via lis/addi and the view array offset via lis/ori.
        manager = ((op(5) & 65535) << 16) + (op(6) & 65535) - (op(6) & 32768) * 2
        return manager + ((op(upper) & 65535) << 16) + (op(lower) & 65535)

    # TU0 goes directly to the timer load. In TU6 a nonzero byte
    # skips that update. On TU0 the same byte belongs to rating zero.
    start = 74 if column == 'tu0' else 73
    first = word("MP16 gang decay", start)
    pause = first & 65535 if first >> 16 == 0x8963 else 0
    reset = word("mp16_gang_reset_return", -13)
    event = word("mp16_enforcer_event_return", -24 if column == "tu0" else -18)
    expected = {
        "mp16_gang_pause": pause,
        "mp16_npc_role": word("MP16 traffic occupant", 19) & 65535,
        "mp16_npc_ordinary": word("MP16 traffic occupant", 22) & 65535,
        "mp16_npc_squad": word("MP16 squad event", 7) & 65535,
        "mp16_gang_manager": decay_address(10, 20),
        "mp16_gang_clock": decay_address(18, 62),
        "mp16_gang_rating": word("MP16 gang decay", 16) & 65535,
        "mp16_gang_active": word("MP16 gang decay", 30) & 65535,
        "mp16_gang_dispatch": word("MP16 gang decay", 51) & 65535,
        "mp16_gang_id": word("MP16 gang transition", 60) & 65535,
        "mp16_gang_reset_register": (reset >> 16) & 31,
        "mp16_controller_bank": reset & 65535,
        "mp16_crowd_views": crowd_view(15, 16),
        "mp16_crowd_eligible": word("MP16 crowd candidate", 38) & 65535,
    }
    failures = 0
    for name, actual in expected.items():
        row = records[name]
        if actual != int(row[column], 16 if row['kind'] == 'data' else 10):
            print('MISMATCH %s %s: AI references %08X' % (column, name, actual))
            failures += 1
    if crowd_view(163, 165) != expected["mp16_crowd_views"] or crowd_view(121, 123) != expected["mp16_crowd_views"] + 4:
        print("MISMATCH %s: expected consecutive crowd views" % column)
        failures += 1
    if word("MP16 gang decay", start + (3 if pause else 0)) != 0x8163003C:
        print("MISMATCH %s: expected gang elapsed time load" % column)
        failures += 1
    if (word("MP16 gang rating", 10) & 65535) * 4 != expected["mp16_gang_rating"]:
        print("MISMATCH %s: gang setter and decay use different ratings" % column)
        failures += 1
    # Each AI branch resumes at the comparison after reading the same
    # two active bytes that gang decay updates. Check the source registers
    # as well as the per-build flag offset.
    for site, resume in (("actor", 28), ("scan", 2), ("response", 29)):
        key = "crackdown_mp16_gang_" + site
        if (word(key, resume - 2) != 0x7D6BEA14 or
                word(key, resume - 1) != (0x896B0000 | expected["mp16_gang_active"]) or
                word(key, resume) != 0x2B0B0000):
            print("MISMATCH %s: expected gang alert comparison at %s" % (column, key))
            failures += 1
    if (word("crackdown_mp16_gang_actor", 24) != 0x817F0098 or
            word("crackdown_mp16_gang_actor", 25) != 0x816B0114 or
            word("crackdown_mp16_gang_response", 24) != 0x817C0114):
        print("MISMATCH %s: expected actor and gang references" % column)
        failures += 1
    if event != (0x83F90000 | expected["mp16_controller_bank"]):
        print("MISMATCH %s: expected bank load from controller in r25" % column)
        failures += 1
    return failures


def check_world(image, column, records):
    def address(name):
        return int(records['MP16 ' + name][column], 16)

    def word(name, index):
        return image.word(address(name) + index * 4)

    def global_ref(name, upper, lower):
        low = word(name, lower)
        return ((word(name, upper) & 65535) << 16) + (low & 65535) - (low & 32768) * 2

    def calls(name, index, target):
        site = address(name) + index * 4
        return image.word(site) == (0x48000001 | ((address(target) - site) & 0x03fffffc))

    def returns_to(key, target):
        site = int(records['mp16_' + key][column], 16) - 4
        return image.word(site) == (0x48000001 | ((address(target) - site) & 0x03fffffc))

    motion = [int(records['mp16_motion_' + k][column], 16) for k in ('transform', 'linear', 'angular')]
    checks = {
        'boss_discovery': (word('reveal boss', 17) & 65535) + (word('reveal boss', 21) & 65535),
        'boss_stats': word('boss killed', 92) & 65535,
        'boss_defeat': (word('boss killed', 96) & 65532) + 4,
        'writer_data': word('write_campaign_bytes', 16) & 65535,
        'writer_size': word('write_campaign_bytes', 8) & 65535,
        'writer_valid': word('write_campaign_bytes', 13) & 65535,
        'skill_virtual': word('save agent skills', 11) & 65535,
        'controller_skills': 292 - struct.unpack('>h', struct.pack('>H', word('save agent skills', 4) & 65535))[0],
        'city_characters': global_ref('city loop', 7, 624 if column == 'tu0' else 627),
        'character_owner': word('character owner', 4) & 65535,
        'owner_bias': 32 if word('character owner', 7) == 0x396BFFE0 else 0,
        'district_manager': global_ref('district spawn', 7, 12),
        'water_manager': global_ref('water height', 5, 10),
        'sync_enabled': global_ref('recompute sync checksum', 7, 8),
        'explosion_manager': global_ref('explosion caller', 0, 1),
        'respawn_event': global_ref('agent respawn', 6, 8),
        'controller_spawn_state': word('respawn state', 28) & 65535,
        'vehicle_wreck': word('wreck transition', 13) & 65535,
    }
    tests = {
        'boss presentation': calls('boss presentation', 65, 'reveal boss'),
        'discovery manager': calls('reveal boss', 40, 'save manager'),
        'discovery save': calls('reveal boss', 42, 'request save'),
        'boss flags': word('reveal boss', 9) == 0x99230090 and word('boss killed', 161) == 0x9BBF0094,
        'boss second member': word('boss killed', 104) == word('boss killed', 92) and
                              word('boss killed', 108) == word('boss killed', 96),
        'dossier pointers': word('dossier request', 6) & 65535 == 108 and
                            word('dossier request', 27) & 65535 == 112,
        'save close': returns_to('save_closed_return', 'save completed'),
        'save busy': word('request save', 5) == 0x897F0004,
        'save reason': calls('request save', 11, 'save reason'),
        'save action': word('request save', 13) == 0x93C30004,
        'skip path': calls('request save', 20 if column == 'tu0' else 23, 'skip save'),
        'skip callback': calls('skip save', 14 if column == 'tu0' else 12, 'save completed'),
        'pickup effect': returns_to('orb_return', 'orb collected'),
        'supply unlock': returns_to('supply_unlock_return', 'unlock supply point'),
        'supply owner': image.word(int(records['mp16_supply_unlock_return'][column], 16) - 84) == 0x7C9C2378,
        'supply table': global_ref('unlock supply point', 6, 10) == int(records['orb_supply_points'][column], 16),
        'prior campaign': returns_to('campaign_read_return', 'read prior guest campaign'),
        'campaign terminator': returns_to('campaign_finish_return', 'preserve guest campaign') and
                               image.word(int(records['mp16_campaign_finish_return'][column], 16) - 12) == 0x38800001,
        'retry route': returns_to('route_retry_return', 'initial route') and
                       image.word(int(records['mp16_route_retry_return'][column], 16) - 8) == 0x807C0058,
        'route assignment': word('initial route', 7) == 0x93DF0084,
        'crowd filter query': calls('crowd nodes', 19, 'spatial query'),
        'crowd descriptor': all(word('spatial query', i) == op for i, op in
                                [(7, 0x817D0008), (75, 0x817D0014), (82, 0x817D0014)]),
        'crowd link capacity': all(word('crowd grid', i) == op for i, op in
                                   [(9, 0x7CBD2B78), (27, 0x815D0004), (35, 0x915F0620)]),
        'crowd link head': word('crowd grid', 259 if column == 'tu0' else 218) == 0x93DF0574,
        'crowd link stride': word('crowd grid', 274 if column == 'tu0' else 231) == 0x396B0008,
        'crowd link pop': word('grid insert', 11) == 0x815F0574 and word('grid insert', 14) == 0x911F0574,
        'city list head': word('city loop', 625 if column == 'tu0' else 628) == 0x3B8B0114,
        'owner conversion': word('character owner', 7) in (0x396BFFE0, 0x556B003E),
        'owner lookup': calls('agent respawn', 20, 'character owner'),
        'district lookups': all(calls('district spawn', i, 'district_at') for i in (22, 34)),
        'district maps': all(word('district spawn', i) & 65535 == 260 for i in (17, 24)),
        'motion vtable': struct.pack('>III', *motion) in image.data,
        'linear velocity': image.word(motion[1]) == 0x396300D0,
        'angular velocity': image.word(motion[2]) == 0x396300E0,
        'chassis': word('vehicle update', 232 if column == 'tu0' else 244) == 0x817F02A4,
        'wreck write': word('wreck transition', 22) == 0x9BDF0000 | checks['vehicle_wreck'],
        'respawn call': calls('agent respawn', 29 if column == 'tu0' else 42, 'respawn state'),
        'point blast': calls('point explosion', 35, 'explosion'),
        'blast manager': calls('explosion caller', 2, 'explosion'),
    }
    for name, index in [('campaign movie', 21 if column == 'tu0' else 22),
                        ('campaign movie start', 9), ('campaign video stream', 16),
                        ('campaign video state', 81)]:
        target = int(records['movie singleton'][column], 16)
        site = address(name) + (index - 1)*4
        tests[name] = (image.word(site) == (0x48000001 | ((target - site) & 0x03fffffc))
                       and word(name, index) == 0x89630098)
    wave = int(records['wave instance setup'][column], 16)
    parts = [image.word(wave + i*4) & 65535 for i in (81, 84, 86, 88)]
    checks['listener_position'] = (parts[0] << 16) + sum(parts[1:])
    decision = int(records['crackdown_mp16_wave_distance'][column], 16)
    tests['wave skip'] = (image.word(decision-8) & 65535 == 240 and
                          image.word(decision + 232) == 0x817F0030)
    # The pickup effect is called immediately after the bank-indexed clear.
    retail = column == 'tu0'
    after = int(records['mp16_orb_return'][column], 16)
    tests['orb bank'] = image.word(after-12) == (0x7D7BE214 if retail else 0x7D7BD214)
    tests['orb clear'] = image.word(after-8) == (0x9B2B0120 if retail else 0x9B0B0120)
    walk = int(records['crackdown_mp16_orb_walk'][column], 16)
    upper = image.word(walk - (47 if retail else 49)*4)
    lower = image.word(walk - (43 if retail else 44)*4)
    checks['orbs'] = ((upper & 65535) << 16) + (lower & 65535) - (lower & 32768)*2
    # Each record's serializer is the second virtual method.
    if column == 'tu0':
        writers = (0x820E6124, 0x820A51A0, 0x820C98A8, 0x820E65EC, 0x820E6154, 0x82083E24)
        catalog, serializer = 0x8250E0D8 + 19*4, 0x826461A0
    else:
        writers = (0x820F0FC4, 0x820AAD44, 0x820D1400, 0x820F1630, 0x820F1004, 0x820856DC)
        catalog, serializer = 0x82574C80 + 23*4, 0x826BE0E0
    for index, slot in enumerate(writers):
        checks[f'world_writers_{index}'] = image.word(slot)
    checks['campaign_time_reader'] = image.word(writers[2] - 4)
    checks['weapon_stride'] = image.word(serializer + 27*4) & 65535
    low = struct.unpack('>h', struct.pack('>H', image.word(catalog + 4) & 65535))[0]
    checks['armory'] = ((image.word(catalog) & 65535) << 16) + low
    for key, value in checks.items():
        row = records['mp16_' + key]
        tests[key] = int(row[column], 16 if row['kind'] == 'data' else 10) == value
    for key, ok in tests.items():
        if not ok:
            print('MISMATCH %s: world %s' % (column, key))
    return len(tests), sum(not ok for ok in tests.values())


def main():
    base_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'out', 'tu6', 'tu0_image.bin')
    tu6_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'out', 'tu6', 'default_image.bin')
    base = Image(base_path, BASE_SHA256)
    tu6 = Image(tu6_path, TU6_SHA256)
    failures = 0
    checked = 0
    with open(MAP, newline='') as handle:
        rows = list(csv.DictReader(handle))
        for row in rows:
            kind, name = row['kind'], row['name']
            if kind in ('fn', 'call') and row['tu0'] and row['tu6']:
                want = re.search(r'ratio (\d\.\d\d)', row['evidence'])
                got = similarity(base, tu6, row)
                if want and got < float(want.group(1)) - 0.02:
                    print('MISMATCH %s %s: similarity %.2f, recorded %s' % (kind, name, got, want.group(1)))
                    failures += 1
                checked += 1
            elif kind in ('site', 'return') or (kind in ('fn', 'call') and (
                    (row['tu6_word'] and not row['tu0']) or (row['tu0_word'] and not row['tu6']))):
                for column, image, word in (('tu0', base, 'tu0_word'), ('tu6', tu6, 'tu6_word')):
                    if row[column]:
                        got = image.word(int(row[column], 16))
                        if got != int(row[word], 16):
                            print('MISMATCH %s %s %s: word %08X, recorded %s' % (kind, name, column, got, row[word]))
                            failures += 1
                        checked += 1
    records = {row['name']: row for row in rows}
    for column, image in [('tu0', base), ('tu6', tu6)]:
        failures += check_registration(image, column, records)
        checked += 7
        failures += check_spawn(image, column, records)
        checked += 11
        failures += check_ai(image, column, records)
        checked += 16
        count, errors = check_world(image, column, records)
        checked += count
        failures += errors
        start = int(records['MP16 apply pad'][column], 16)
        high = image.word(start + 11 * 4)
        low = image.word(start + 14 * 4)
        count = ((high & 65535) << 16) + (low & 65535) - (low & 32768) * 2
        if count != int(records['mp16_action_count'][column], 16):
            print('MISMATCH %s: input action count at %08X' % (column, count))
            failures += 1
        checked += 1
    print('checked %d entries, %d mismatches' % (checked, failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
