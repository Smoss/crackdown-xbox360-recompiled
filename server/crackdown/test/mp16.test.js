import assert from 'node:assert/strict';
import { test } from 'node:test';
import { befriend, buildParty, greeted, makeHub } from './harness.js';

for (const guest of ['tu6', 'base']) {
  for (const size of [4, 6, 16]) test(`${guest} MP16 star routes ${size} seats through the host`, () => {
    const env = makeHub({ maxParty: null });
    const { rooms, clients, match, token } = buildParty(env, size, { clientOptions: { guest, build: 3 } });
    const [host, a] = rooms;
    for (const [i, r] of rooms.entries()) {
      assert.equal(r.helloReply.code, 'ok');
      assert.equal(r.call('match.endpoint', { port: 7001 + i }).code, 'ok');
    }
    assert.equal(host.events('match.peer').length, size - 1);
    for (const [i, guest] of rooms.entries()) {
      if (!i) continue;
      assert.deepEqual(guest.events('match.peer').map(p => p.slot), [1]);
      assert.equal(host.call('match.transport', { peer: i + 1, transport: 'relay' }).code, 'ok');
    }
    assert.equal(a.call('match.transport', { peer: 3, transport: 'relay' }).code, 'bad_request');
    assert.equal(a.call('match.link', { peer: 3, state: 'connected' }).code, 'bad_request');
    a.relay(a.frame(3, token));
    assert.equal(env.rooms.ensure(match).room.stats().drops.dst_invalid, 1);
    // Exercise simultaneous 30 Hz input and chassis traffic, plus 10 Hz
    // pose reports. Run beyond the token bucket's initial burst allowance.
    const frames = 1800;
    for (let frame = 0; frame < frames; ++frame) {
      for (let i = 1; i < size; ++i) {
        rooms[i].relay(rooms[i].frame(1, token, frame, new Uint8Array(260)));
        host.relay(host.frame(i + 1, token, 3 * frame, new Uint8Array(80 * size + 48)));
        host.relay(host.frame(i + 1, token, 3 * frame + 1, new Uint8Array(1376)));
        if (frame % 3 === 0) {
          rooms[i].relay(rooms[i].frame(1, token, frames + frame, new Uint8Array(64)));
          host.relay(host.frame(i + 1, token, 3 * frame + 2, new Uint8Array(40 + 20 * size)));
        }
      }
      env.advance(frame % 3 === 2 ? 34 : 33);
    }
    for (const guest of rooms.slice(1)) assert.equal(guest.binary.length, frames * 2 + frames / 3);
    assert.equal(host.binary.length, (frames + frames / 3) * (size - 1));
    assert.equal(clients.at(-1).call('party.leave').code, 'ok');
    assert.equal(host.call('ping').code, 'ok');
  });

  test(`six-seat ${guest} lobby reuses kicked slot four without replacing other sockets`, () => {
    const env = makeHub({ maxParty: null });
    const clientOptions = { guest, build: 3 };
    const { clients, rooms, match } = buildParty(env, 6, { clientOptions });
    const host = clients[0];
    assert.equal(host.call('party.kick', { player: clients[3].who.player }).code, 'ok');
    assert.ok(rooms[3].closedWith);
    env.advance(2100);
    const replacement = greeted(env, 222, clientOptions);
    befriend(host, replacement);
    const invite = host.call('invite.send', { player: replacement.who.player });
    const accepted = replacement.call('invite.accept', { invite: invite.invite });
    assert.equal(accepted.slot, 4);
    const fresh = env.room(match, replacement.who);
    assert.equal(fresh.hello(accepted).generation, 2);
    for (const slot of [1, 2, 3, 5, 6]) {
      const room = rooms[slot - 1];
      assert.equal(room.helloReply.generation, 1);
      assert.equal(room.call('ping').code, 'ok');
      assert.equal(room.events('match.left').at(-1).slot, 4);
    }
  });

  test(`${guest} MP16 excludes other guest images and standard co-op`, () => {
    const env = makeHub({ maxParty: null });
    const host = greeted(env, 1, { guest, build: 3 });
    const other = greeted(env, 2, { guest: guest === 'tu6' ? 'base' : 'tu6', build: 3 });
    const stock = greeted(env, 3, { guest, build: 2 });
    const peer = greeted(env, 4, { guest, build: 3 });
    for (const player of [other, stock, peer]) befriend(host, player);
    const room = host.call('pm.host', { slots: 16, privacy: 'public' });
    assert.equal(room.code, 'ok');
    for (const player of [other, stock]) {
      assert.equal(host.call('invite.send', { player: player.who.player }).code, 'version_mismatch');
      assert.equal(player.call('pm.join', { session: room.session }).code, 'version_mismatch');
      assert.deepEqual(player.call('lobby.sessions').sessions, []);
      assert.deepEqual(player.call('pm.search').sessions, []);
    }
    assert.equal(peer.call('pm.join', { session: room.session }).code, 'ok');
  });
}
