import { Component, Input, OnDestroy } from '@angular/core';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { catchError, firstValueFrom, of, timeout, timer } from 'rxjs';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';

// Lottup AxeOS: update every miner in the Swarm, one at a time. The next one
// only starts when the last one is back on the new version and hashing, so a
// bad release stops at the first miner. This miner goes last.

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

  private gone = false;

  constructor(private http: HttpClient, private i18n: LottupI18nService) {}

  async updateAll() {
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
        else if (!await this.update(r)) this.stopped = true;
      }
    } finally {
      this.busy = false;
    }
  }

  /** False when the miner didn't come back well, so the others must not follow. */
  private async update(r: IRow): Promise<boolean> {
    r.state = 'checking';
    const before = await this.get<any>(`${r.url}/api/system/info`);
    if (!before) return this.leave(r, 'No answer');
    r.version = before.version;
    if (before.miningPaused) return this.leave(r, 'Mining is paused there');
    // Without this there'd be no telling whether the new version hashes
    if (!(before.hashRate > 0)) return this.leave(r, "It isn't hashing now, so it can't show whether the update works");
    const tune = await this.get<any>(`${r.url}/api/autotune`);
    if (tune?.state === 'running') return this.leave(r, 'Autotune is running there');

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
    let limit = Date.now() + INSTALL_LIMIT_MS;
    while (Date.now() < limit) {
      await this.wait();
      if (this.gone) return false;
      const status = await this.get<any>(`${r.url}/api/lottup/update/status`);
      if (status?.state === 'error') return this.leave(r, status.message);   // it kept the version it had
      if (status) r.progress = status.progress;
      if (status?.state === 'done' || status?.state === 'idle') break;       // idle: it restarted already
    }

    r.state = 'restarting';
    limit = Date.now() + RETURN_LIMIT_MS;
    let back = false;
    while (Date.now() < limit) {
      await this.wait();
      if (this.gone) return false;
      const info = await this.get<any>(`${r.url}/api/system/info`);
      back = !!info && info.version !== before.version;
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
