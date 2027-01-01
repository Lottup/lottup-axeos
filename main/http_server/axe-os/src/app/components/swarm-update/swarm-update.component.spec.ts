import { ComponentFixture, TestBed, fakeAsync, flush, tick } from '@angular/core/testing';
import { HttpErrorResponse, HttpResponse, provideHttpClient, withInterceptors } from '@angular/common/http';
import { of, throwError } from 'rxjs';

import { SwarmUpdateComponent, firmwareVersion, supportsBoard } from './swarm-update.component';

const OLD = 'v2.15.4-lottup.5', NEW = 'v2.15.4-lottup.6';

/** A pretend miner that takes 6 seconds to install and 30 to restart. */
class Miner {
  version = OLD;
  hashRate = 1200;
  paused = false;
  tuning = false;
  locked = false;
  rollsBack = false;
  hashesAfter = true;
  answerLost = false;
  downloadFails = false;
  lottup = true;
  board: string | undefined = '601';
  next = NEW;             // the version it runs after an install
  installedAt = 0;
  constructor(public name: string, public mac: string) {}

  answer(path: string): any {
    const since = this.installedAt ? Date.now() - this.installedAt : 0;
    if (this.installedAt && !this.downloadFails && since > 9000) {
      if (since < 39000) return undefined;    // restarting
      if (!this.rollsBack) this.version = this.next;
      this.hashRate = this.hashesAfter && since > 60000 ? 1200 : 0;
    }
    switch (path) {
      case '/api/system/info': return { version: this.version, hashRate: this.hashRate, hostname: this.name, macAddr: this.mac, miningPaused: this.paused, boardVersion: this.board };
      case '/api/autotune': return { state: this.tuning ? 'running' : 'idle' };
      case '/api/lottup/update/check': return { newer: this.version === OLD };
      case '/api/lottup/update/install':
        if (this.locked) return 403;
        this.installedAt = Date.now();
        return this.answerLost ? undefined : {};
      case '/api/system/OTA':
        if (this.locked) return 403;
        this.installedAt = Date.now();
        return undefined;    // it restarts without a readable answer
      case '/api/lottup/update/status':
        if (!this.lottup) return undefined;
        if (since > 39000) return { state: 'idle', progress: 0 };
        if (this.downloadFails && since > 3000) return { state: 'error', progress: 40, message: 'The download was interrupted' };
        return since > 6000 ? { state: 'done', progress: 100 } : { state: 'downloading', progress: 50 };
    }
  }
}

describe('SwarmUpdateComponent', () => {
  let fixture: ComponentFixture<SwarmUpdateComponent>;
  let c: SwarmUpdateComponent;
  let own: Miner, a: Miner, b: Miner;
  let installs: string[];

  beforeEach(() => {
    own = new Miner('own', 'OO'); a = new Miner('a', 'AA'); b = new Miner('b', 'BB');
    installs = [];
    TestBed.configureTestingModule({
      declarations: [SwarmUpdateComponent],
      providers: [provideHttpClient(withInterceptors([req => {
        const m = req.url.match(/^(?:http:\/\/([^/]+))?(\/.*)$/)!;
        const miner = m[1] ? [a, b, own].find(x => x.name === m[1])! : own;
        if (m[2].endsWith('/install') || m[2].endsWith('/OTA')) {
          // Whoever went before must be done
          for (const x of [a, b, own]) if (x !== miner && x.installedAt && !x.downloadFails) expect(x.hashRate).toBeGreaterThan(0);
          installs.push(miner.name);
        }
        const body = miner.answer(m[2]);
        return body === undefined || typeof body === 'number'
          ? throwError(() => new HttpErrorResponse({ status: body ?? 0 })) : of(new HttpResponse({ body }));
      }]))],
    });
    fixture = TestBed.createComponent(SwarmUpdateComponent);
    c = fixture.componentInstance;
    c.miners = [own, a, b].map(m => ({ connectionAddress: m.name, displayName: m.name, macAddr: m.mac }));
    spyOn(window, 'confirm').and.returnValue(true);
  });

  const run = () => {
    c.updateAll();
    tick(60 * 60000);
    flush();
    expect(c.busy).toBeFalse();
    return c.rows.map(r => `${r.name} ${r.state}`);
  };

  it('updates one at a time, this miner last', fakeAsync(() => {
    expect(run()).toEqual(['a updated', 'b updated', 'own updated']);
    expect(installs).toEqual(['a', 'b', 'own']);
    expect(c.rows[0].version).toBe(NEW);
  }));

  it('stops when a miner goes back to its old version', fakeAsync(() => {
    a.rollsBack = true;
    expect(run()).toEqual(['a failed', 'b notStarted', 'own notStarted']);
    expect(installs).toEqual(['a']);
    expect(c.stopped).toBeTrue();
  }));

  it("stops when a miner comes back but doesn't hash", fakeAsync(() => {
    a.hashesAfter = false;
    expect(run()).toEqual(['a failed', 'b notStarted', 'own notStarted']);
    expect(c.rows[0].message).toContain('not hashing');
  }));

  it('leaves miners alone that are busy, locked or up to date, and goes on', fakeAsync(() => {
    a.tuning = true;
    b.version = NEW;
    own.locked = true;
    expect(run()).toEqual(['a skipped', 'b current', 'own skipped']);
    expect(a.installedAt + b.installedAt + own.installedAt).toBe(0);
  }));

  it("doesn't update a miner that isn't hashing, since it can't prove the update works", fakeAsync(() => {
    a.hashRate = 0;
    expect(run()).toEqual(['a skipped', 'b updated', 'own updated']);
    expect(installs).toEqual(['b', 'own']);
  }));

  it('still waits for a miner whose answer to the install got lost', fakeAsync(() => {
    a.answerLost = true;
    expect(run()).toEqual(['a updated', 'b updated', 'own updated']);
  }));

  it('goes on after a failed download, because that miner kept its version', fakeAsync(() => {
    a.downloadFails = true;
    expect(run()).toEqual(['a skipped', 'b updated', 'own updated']);
    expect(c.rows[0].message).toBe('The download was interrupted');
  }));

  it('starts nothing more once the page is left', fakeAsync(() => {
    c.updateAll();
    tick(10000);
    fixture.destroy();
    tick(60 * 60000);
    expect(installs).toEqual(['a']);
  }));

  /** An esp-miner.bin, as far as the page looks at it. */
  const image = (version: string, project = 'esp-miner', boards = ['600', '601', '1201']) => {
    const bytes = new Uint8Array(256);
    bytes.set(new TextEncoder().encode(boards.join('\0') + '\0'), 160);
    bytes[0] = 0xE9;
    new DataView(bytes.buffer).setUint32(32, 0xABCD5432, true);
    bytes.set(new TextEncoder().encode(version), 48);
    bytes.set(new TextEncoder().encode(project), 80);
    return bytes.buffer;
  };
  const FILE = 'v2.15.4-lottup.8-dev';
  const runFile = () => {
    for (const m of [own, a, b]) m.next = FILE;
    c.file = { name: 'esp-miner.bin', version: FILE, data: image(FILE) };
    c.updateAll(true);
    tick(60 * 60000);
    flush();
    expect(c.busy).toBeFalse();
    return c.rows.map(r => `${r.name} ${r.state}`);
  };

  it('reads the version from a firmware file, and refuses other files', () => {
    expect(firmwareVersion(image(FILE))).toBe(FILE);
    expect(firmwareVersion(image(FILE, 'something-else'))).toBe('');
    expect(firmwareVersion(new Uint8Array(4000).buffer)).toBe('');
    expect(firmwareVersion(new Uint8Array(10).buffer)).toBe('');
  });

  it('sends a chosen file to the miners that are not on its version', fakeAsync(() => {
    own.version = FILE;
    expect(runFile()).toEqual(['a updated', 'b updated', 'own current']);
    expect(installs).toEqual(['a', 'b']);
    expect(c.rows[0].version).toBe(FILE);
  }));

  it('forgets an earlier result when a file is chosen', fakeAsync(() => {
    run();
    expect(c.rows.length).toBe(3);
    c.chooseFile({ files: [], value: '' } as any);
    expect(c.rows).toEqual([]);
  }));

  it('with a file, leaves locked miners and other firmware alone, and goes on', fakeAsync(() => {
    a.locked = true; b.lottup = false;
    expect(runFile()).toEqual(['a skipped', 'b skipped', 'own updated']);
    expect(installs).toEqual(['a', 'own']);
  }));

  it('with a file, leaves a miner alone whose board the file does not know', fakeAsync(() => {
    a.board = 'nerdoctaxe-3.1'; b.board = undefined;
    expect(runFile()).toEqual(['a skipped', 'b skipped', 'own updated']);
    expect(installs).toEqual(['own']);
    expect(c.rows[0].message).toBe("This file doesn't support its board (nerdoctaxe-3.1)");
    expect(c.rows[1].message).toBe("It doesn't say which board it is, so this file may not suit it");
  }));

  it('finds a board in a file only as a whole name', () => {
    const file = image(FILE, 'esp-miner', ['600', '1201', 'nerdoctaxe-3.1']);
    expect(supportsBoard(file, '600')).toBeTrue();
    expect(supportsBoard(file, '1201')).toBeTrue();
    expect(supportsBoard(file, 'nerdoctaxe-3.1')).toBeTrue();
    expect(supportsBoard(file, '601')).toBeFalse();
    expect(supportsBoard(file, '120')).toBeFalse();       // only the start of 1201
    expect(supportsBoard(file, 'nerdoctaxe-3')).toBeFalse();
    expect(supportsBoard(file, '')).toBeFalse();
  });

  it('with a file, stops when a miner comes back on its old version', fakeAsync(() => {
    a.rollsBack = true;
    expect(runFile()).toEqual(['a failed', 'b notStarted', 'own notStarted']);
  }));
});
