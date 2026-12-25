import { Component, Input } from '@angular/core';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { catchError, firstValueFrom, of, timeout } from 'rxjs';
import { ToastrService } from 'ngx-toastr';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';
import { checkAddress, payoutAddress } from 'src/app/utils/btc-address';

// Lottup AxeOS: copy this miner's pools, electricity tariff and alerts to the
// other miners in the Swarm. Nothing that depends on the hardware is copied:
// frequency, voltage and the speeds in the tariff schedule stay as they are.

export interface IMiner {
  connectionAddress: string;
  address?: string;
  displayName?: string;
  macAddr?: string;
}

interface IResult {
  name: string;
  state: 'waiting' | 'busy' | 'done' | 'partly' | 'failed';
  messages: string[];
}

const REQUEST_TIMEOUT = 10000;

@Component({
  selector: 'app-swarm-copy',
  templateUrl: './swarm-copy.component.html',
  standalone: false
})
export class SwarmCopyComponent {
  @Input() miners: IMiner[] = [];

  public open = false;
  public busy = false;
  public pools = false;
  public tariff = true;
  public alerts = true;
  public left = new Set<string>();     // miners the user unticked
  public results: IResult[] = [];

  private ownMac?: string;

  constructor(private http: HttpClient, private toastr: ToastrService, private i18n: LottupI18nService) {
    this.http.get<{ macAddr?: string }>('/api/system/info').pipe(catchError(() => of(undefined)))
      .subscribe(i => this.ownMac = i?.macAddr);
  }

  get others(): IMiner[] {
    return this.miners.filter(m => m.connectionAddress && m.connectionAddress !== window.location.hostname
      && !(this.ownMac && m.macAddr === this.ownMac));
  }

  get chosen(): IMiner[] {
    return this.others.filter(m => !this.left.has(m.connectionAddress));
  }

  name(m: IMiner): string {
    return m.displayName || m.address || m.connectionAddress;
  }

  toggle(m: IMiner) {
    if (!this.left.delete(m.connectionAddress)) this.left.add(m.connectionAddress);
  }

  async copy() {
    const targets = this.chosen;
    if (this.busy || !targets.length) return;
    this.busy = true;
    this.results = [];
    try {
      const backup = await firstValueFrom(this.http.get<any>('/api/lottup/backup').pipe(timeout(REQUEST_TIMEOUT)));
      if (this.pools && !this.usablePools(backup.settings)) {
        this.toastr.error('This miner has no main pool to copy');
        return;
      }
      if (!confirm(this.question(targets.length, backup.settings))) return;

      this.results = targets.map(m => ({ name: this.name(m), state: 'waiting' as const, messages: [] }));
      for (let i = 0; i < targets.length; i++) await this.copyTo(targets[i], this.results[i], backup);
    } catch (err) {
      this.toastr.error((err as HttpErrorResponse)?.status === 403
        ? 'This miner is locked. Unlock it on the Lottup settings page first.' : "Could not read this miner's settings");
    } finally {
      this.busy = false;
    }
  }

  private question(count: number, settings: any): string {
    const t = (s: string) => this.i18n.t(s);
    const lines = [t(`Copy to ${count} of your miners? What they have now is replaced.`)];
    if (this.pools) {
      const main = settings.pools.find((p: any) => p.id === settings.primaryPoolIndex);
      const backup = settings.pools.find((p: any) => p.id === settings.secondaryPoolIndex && p.id !== settings.primaryPoolIndex);
      const [first, second] = backup && settings.useFallbackStratum ? [backup, main] : [main, backup];
      lines.push(t(`They will mine to ${payoutAddress(first.stratumUser)} on ${first.stratumURL}, and restart to connect.`));
      if (second) lines.push(t(`The other pool: ${payoutAddress(second.stratumUser)} on ${second.stratumURL}.`));
    }
    return lines.join('\n\n');
  }

  private usablePools(settings: any): boolean {
    return (settings?.pools ?? []).some((p: any) => p.id === settings.primaryPoolIndex && p.stratumURL && p.stratumUser);
  }

  private async copyTo(m: IMiner, r: IResult, backup: any) {
    const url = `http://${m.connectionAddress}`;
    r.state = 'busy';
    let copied = false;

    if (this.tariff || this.alerts) {
      const s = backup.lottup;
      const error = await this.send('POST', `${url}/api/lottup/settings`, {
        ...(this.alerts ? { alerts: s.alerts } : {}),
        // Not the frequencies and voltages: those belong to the hardware
        ...(this.tariff ? {
          electricity: s.electricity,
          schedule: { cheapStart: s.schedule.cheapStart, cheapEnd: s.schedule.cheapEnd, timezone: s.schedule.timezone },
        } : {}),
      });
      if (error === 404) r.messages.push('Tariff and alerts need Lottup AxeOS on that miner');
      else if (error !== undefined) r.messages.push(this.explain(error));
      else copied = true;
    }

    if (this.pools && !r.messages.includes(this.explain(403)) && !r.messages.includes(this.explain(0))) {
      const problem = await this.copyPools(url, backup.settings);
      if (problem) r.messages.push(problem);
      else copied = true;
    }
    r.state = !copied ? 'failed' : r.messages.length ? 'partly' : 'done';
  }

  private async copyPools(url: string, source: any): Promise<string | undefined> {
    let info: any;
    try {
      info = await firstValueFrom(this.http.get<any>(`${url}/api/system/info`).pipe(timeout(REQUEST_TIMEOUT)));
    } catch {
      return this.explain(0);
    }
    // Older firmware would say yes and ignore the list
    if (!Array.isArray(info?.pools)) return 'Its firmware is too old to copy pools to';

    const ids = source.pools.map((p: any) => p.id);
    const error = await this.send('PATCH', `${url}/api/system`, {
      pools: source.pools.map((p: any) => ({
        ...p, stratumUser: this.keepWorker(p.stratumUser, info.pools.find((o: any) => o.id === p.id)?.stratumUser, info.hostname),
      })),
      primaryPoolIndex: source.primaryPoolIndex,
      // Without a backup pool here, don't leave the other miner's old one in use
      secondaryPoolIndex: ids.includes(source.secondaryPoolIndex) ? source.secondaryPoolIndex : source.primaryPoolIndex,
      useFallbackStratum: ids.includes(source.secondaryPoolIndex) ? source.useFallbackStratum : 0,
    });
    if (error !== undefined) return this.explain(error);

    // The connection often drops before the answer arrives, so that's no error
    const restart = await this.send('POST', `${url}/api/system/restart`, {});
    return restart === undefined || restart === 0 ? undefined : 'Copied, but restart it to use the new pools';
  }

  /** "address.worker": the address is copied, but every miner keeps its own worker name. */
  private keepWorker(user: string, current: string | undefined, hostname: string | undefined): string {
    const address = payoutAddress(user);
    if (!user.includes('.')) return user;
    if (current?.startsWith(`${address}.`)) return current;
    // A pool account: a worker name it doesn't know might be refused
    if (checkAddress(address) !== 'valid') return user;
    const own = current?.includes('.') && checkAddress(payoutAddress(current)) === 'valid' ? current.slice(current.indexOf('.') + 1) : hostname;
    return own ? `${address}.${own}` : user;
  }

  /** undefined when it worked, otherwise the HTTP status (0: no answer). */
  private async send(method: string, url: string, body: object): Promise<number | undefined> {
    try {
      await firstValueFrom(this.http.request(method, url, { body, responseType: 'text' }).pipe(timeout(REQUEST_TIMEOUT)));
      return undefined;
    } catch (err) {
      return (err as HttpErrorResponse)?.status ?? 0;
    }
  }

  private explain(status: number): string {
    if (status === 0) return 'No answer';
    if (status === 403) return 'Locked: unlock it on its own Lottup settings page first';
    return 'It refused the settings';
  }
}
