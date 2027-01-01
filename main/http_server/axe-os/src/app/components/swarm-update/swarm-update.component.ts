import { Component, Input, OnDestroy } from '@angular/core';
import { HttpClient, HttpErrorResponse, HttpEventType } from '@angular/common/http';
import { catchError, firstValueFrom, of, timeout, timer } from 'rxjs';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';

// Lottup AxeOS: update every miner in the Swarm, one at a time. The next one
// only starts when the last one is back on the new version and hashing, so a
// bad release stops at the first miner. This miner goes last.
//
// Either each miner fetches the latest release itself, or a firmware file
// chosen here is sent to every miner that isn't on that file's version yet.

export interface IMiner {
  connectionAddress: string;
  address?: string;
  displayName?: string;
  macAddr?: string;
}

type State = 'waiting' | 'checking' | 'installing' | 'restarting' | 'updated' | 'current' | 'skipped' | 'failed' | 'notStarted';

interface IRow {
  name: string;
  url: string;          // '' for this miner
  state: State;
  progress: number;
  message: string;
  version: string;
}

const POLL_MS = 3000;
const INSTALL_LIMIT_MS = 10 * 60000;
const RETURN_LIMIT_MS = 10 * 60000;    // restart, connect and hash again

@Component({
  selector: 'app-swarm-update',
  templateUrl: './swarm-update.component.html',
  standalone: false
})
export class SwarmUpdateComponent implements OnDestroy {
  @Input() miners: IMiner[] = [];

  public open = false;
  public busy = false;
  public stopped = false;
  public rows: IRow[] = [];

  public file?: { name: string; version: string; data: ArrayBuffer };
  public fileError = '';

  private gone = false;

  constructor(private http: HttpClient, private i18n: LottupI18nService) {}

  /** Reads the version out of a chosen esp-miner.bin. */
  async chooseFile(input: HTMLInputElement) {
    const chosen = input.files?.[0];
    input.value = '';
    this.file = undefined;
    this.fileError = '';
    if (!this.busy) this.rows = [];   // an earlier result says nothing about this file
    if (!chosen) return;
    const data = await chosen.arrayBuffer();
    const version = firmwareVersion(data);
    if (version) this.file = { name: chosen.name, version, data };
    else this.fileError = "This isn't an AxeOS firmware file (esp-miner.bin)";
  }

  async updateAll(file = false) {
    const target = file ? this.file : undefined;
    if (file && !target) return;
    if (this.busy || !confirm(this.i18n.t('Update all miners, one by one? Each one stops mining for a minute or two.'))) return;
    this.busy = true;
    this.stopped = false;
    this.rows = [];
    try {
      const own = await this.get<any>('/api/system/info');
      if (!own) return;
      const isOwn = (m: IMiner) => m.connectionAddress === window.location.hostname || (!!own.macAddr && m.macAddr === own.macAddr);
      const row = (name: string, url: string): IRow => ({ name, url, state: 'waiting', progress: 0, message: '', version: '' });
      this.rows = [
        ...this.miners.filter(m => m.connectionAddress && !isOwn(m))
          .map(m => row(m.displayName || m.address || m.connectionAddress, `http://${m.connectionAddress}`)),
        row(own.hostname, ''),
      ];
      for (const r of this.rows) {
        if (this.gone) return;
        if (this.stopped) r.state = 'notStarted';
        else if (!await this.update(r, target)) this.stopped = true;
      }
    } finally {
      this.busy = false;
    }
  }

  /** False when the miner didn't come back well, so the others must not follow. */
  private async update(r: IRow, file?: { version: string; data: ArrayBuffer }): Promise<boolean> {
    r.state = 'checking';
    const before = await this.get<any>(`${r.url}/api/system/info`);
    if (!before) return this.leave(r, 'No answer');
    r.version = before.version;
    if (before.miningPaused) return this.leave(r, 'Mining is paused there');
    // Without this there'd be no telling whether the new version hashes
    if (!(before.hashRate > 0)) return this.leave(r, "It isn't hashing now, so it can't show whether the update works");
    const tune = await this.get<any>(`${r.url}/api/autotune`);
    if (tune?.state === 'running') return this.leave(r, 'Autotune is running there');

    let limit = 0;
    if (file) {
      if (before.version === file.version) {
        r.state = 'current';
        return true;
      }
      // Only miners that run Lottup AxeOS get the file
      if (!await this.get<any>(`${r.url}/api/lottup/update/status`)) return this.leave(r, "It isn't running Lottup AxeOS");
      // A file that doesn't know this miner's board would leave it unable to mine
      const board = String(before.boardVersion ?? '');
      if (!board) return this.leave(r, "It doesn't say which board it is, so this file may not suit it");
      if (!supportsBoard(file.data, board)) return this.leave(r, `This file doesn't support its board (${board})`);
      r.state = 'installing';
      const err = await this.send(r, file.data);
      if (this.gone) return false;
      if (err?.status === 403) return this.leave(r, 'Locked: unlock its own Lottup settings page first');
      if (err?.status) return this.leave(r, 'It refused the file and kept the version it had');
      // No readable answer: older versions restart without one, so wait and see
    } else {
      const check = await this.get<any>(`${r.url}/api/lottup/update/check`, 45000);
      if (!check) return this.leave(r, 'It could not check for updates. Is it running Lottup AxeOS?');
      if (check.error) return this.leave(r, check.error);
      if (!check.newer) {
        r.state = 'current';
        return true;
      }

      try {
        await firstValueFrom(this.http.post(`${r.url}/api/lottup/update/install`, {}).pipe(timeout(10000)));
      } catch (err) {
        if ((err as HttpErrorResponse)?.status === 403) return this.leave(r, 'Locked: unlock its own Lottup settings page first');
        // The answer may have got lost, or an automatic update was already running
        const status = await this.get<any>(`${r.url}/api/lottup/update/status`);
        if (!status) {
          r.state = 'failed';
          r.message = "It stopped answering, so it may or may not be updating";
          return false;
        }
        if (status.state === 'idle' || status.state === 'error') return this.leave(r, 'Could not start the update');
      }
      r.state = 'installing';
      limit = Date.now() + INSTALL_LIMIT_MS;
      while (Date.now() < limit) {
        await this.wait();
        if (this.gone) return false;
        const status = await this.get<any>(`${r.url}/api/lottup/update/status`);
        if (status?.state === 'error') return this.leave(r, status.message);   // it kept the version it had
        if (status) r.progress = status.progress;
        if (status?.state === 'done' || status?.state === 'idle') break;       // idle: it restarted already
      }

    }

    r.state = 'restarting';
    limit = Date.now() + RETURN_LIMIT_MS;
    let back = false;
    while (Date.now() < limit) {
      await this.wait();
      if (this.gone) return false;
      const info = await this.get<any>(`${r.url}/api/system/info`);
      back = !!info && (file ? info.version === file.version : info.version !== before.version);
      if (back) r.version = info.version;
      if (back && info.hashRate > 0) {
        r.state = 'updated';
        return true;
      }
    }
    r.state = 'failed';
    r.message = back ? "It's on the new version, but not hashing after 10 minutes" : "It didn't come back on the new version within 10 minutes";
    return false;
  }

  /** Nothing changed on this miner, so the next one can go ahead. */
  private leave(r: IRow, message: string): boolean {
    r.state = 'skipped';
    r.message = message;
    return true;
  }

  /** Sends the file to a miner. Resolves with the error, if there was one. */
  private send(r: IRow, data: ArrayBuffer): Promise<HttpErrorResponse | undefined> {
    return new Promise(resolve => this.http.post(`${r.url}/api/system/OTA`, data, {
      reportProgress: true, observe: 'events', responseType: 'text',
      headers: { 'Content-Type': 'application/octet-stream' },
    }).pipe(timeout(INSTALL_LIMIT_MS)).subscribe({
      next: e => {
        if (e.type === HttpEventType.UploadProgress && e.total) r.progress = Math.round(100 * e.loaded / e.total);
      },
      error: err => resolve(err),
      complete: () => resolve(undefined),
    }));
  }

  private get<T>(url: string, limit = 8000): Promise<T | undefined> {
    return firstValueFrom(this.http.get<T>(url).pipe(timeout(limit), catchError(() => of(undefined))));
  }

  private wait(): Promise<unknown> {
    return firstValueFrom(timer(POLL_MS));
  }

  ngOnDestroy() {
    this.gone = true;
  }
}

/**
 * The version inside an esp-miner.bin, or '' when it isn't one. An ESP32 app
 * image starts with 0xE9, and its description (magic, version, project name)
 * follows the 24-byte image header and the 8-byte segment header.
 */
export function firmwareVersion(data: ArrayBuffer): string {
  if (data.byteLength < 144) return '';
  const view = new DataView(data);
  if (view.getUint8(0) !== 0xE9 || view.getUint32(32, true) !== 0xABCD5432) return '';
  const text = (offset: number) => {
    const bytes = new Uint8Array(data, offset, 32);
    const end = bytes.indexOf(0);
    return new TextDecoder().decode(bytes.subarray(0, end < 0 ? 32 : end));
  };
  return text(80) === 'esp-miner' ? text(48) : '';
}

/**
 * Whether a firmware file knows a board. The firmware lists the boards it
 * supports by name ("601", "nerdoctaxe-3.1"), so a file for a board holds
 * that name as a whole text, ending in a zero byte. The firmware's own
 * online update checks the NerdOctaxe the same way.
 */
export function supportsBoard(data: ArrayBuffer, board: string): boolean {
  const bytes = new Uint8Array(data);
  const name = [...new TextEncoder().encode(board), 0];
  if (name.length < 2) return false;
  for (let i = bytes.indexOf(name[0]); i >= 0 && i + name.length <= bytes.length; i = bytes.indexOf(name[0], i + 1)) {
    if (name.every((b, k) => bytes[i + k] === b)) return true;
  }
  return false;
}
