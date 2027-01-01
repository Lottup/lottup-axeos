import { Component, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, exhaustMap, forkJoin, of, takeUntil, timeout, timer } from 'rxjs';
import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import { LiveDataService } from 'src/app/services/live-data.service';

// Lottup AxeOS: how each ASIC is doing, averaged over the last minute,
// for this miner and for the other miners the Swarm page knows.

type State = 'good' | 'some' | 'errors' | 'low' | 'off';

export interface IChip {
  hashrate: number;   // GH/s
  percent: number;    // of what one chip should do
  error: number;      // %
  domains: number[];  // GH/s
  state: State;
}

interface ISample {
  time: number;
  chips: { total: number; error: number; domains: number[] }[];
}

const AVERAGE_MS = 60000;
const LOW_PERCENT = 75;
const OFF_PERCENT = 5;
const DEFAULT_ERROR_TARGET = 3;   // %, what autotune aims for unless the owner chose otherwise
const SWARM_DATA = 'SWARM_DATA';   // written by the Swarm page
const OTHERS_EVERY_MS = 5000;
const TUNING_EVERY_MS = 60000;

/** The chips of one miner. */
export class MinerChips {
  public info?: ISystemInfo;
  public chips: IChip[] = [];
  public expected = 0;
  public unreachable = false;
  /** The miner's own error target in %: errors up to it are good, over twice it are many. */
  public errorTarget = DEFAULT_ERROR_TARGET;
  /** How far each chip runs from the miner's frequency, in MHz. Empty on a board with one frequency for all. */
  public offsets: number[] = [];

  private samples: ISample[] = [];
  private frequency?: number;

  constructor(public name: string, public readonly url = '') { }

  update(info: ISystemInfo, now: number) {
    this.info = info;
    this.unreachable = false;
    if (info.hostname) this.name = info.hostname;
    const asics = info.hashrateMonitor?.asics ?? [];

    // Values from before a pause or a new frequency would skew the average
    if (info.miningPaused || info.frequency !== this.frequency) this.samples = [];
    this.frequency = info.frequency;

    this.samples.push({
      time: now,
      chips: asics.map(a => ({ total: a.total ?? 0, error: a.errorHashrate ?? 0, domains: a.domains ?? [] })),
    });
    this.samples = this.samples.filter(s => now - s.time <= AVERAGE_MS && s.chips.length === asics.length);

    this.expected = asics.length ? (info.expectedHashrate ?? 0) / asics.length : 0;
    const mean = (pick: (s: ISample) => number) => this.samples.reduce((sum, s) => sum + pick(s), 0) / this.samples.length;
    this.chips = asics.map((asic, i) => {
      const hashrate = mean(s => s.chips[i].total);
      const error = hashrate > 0 ? mean(s => s.chips[i].error) / hashrate * 100 : 0;
      const percent = this.expected > 0 ? hashrate / this.expected * 100 : 0;
      const state: State = percent < OFF_PERCENT ? 'off' : percent < LOW_PERCENT ? 'low'
        : error > this.errorTarget * 2 ? 'errors' : error > this.errorTarget ? 'some' : 'good';
      return { hashrate, percent, error, state, domains: (asic.domains ?? []).map((_, d) => mean(s => s.chips[i].domains[d] ?? 0)) };
    });
  }

  /** The frequency a chip runs at. */
  chipFrequency(index: number): number {
    return (this.info?.frequency ?? 0) + (this.offsets[index] ?? 0);
  }

  get goodCount(): number {
    return this.chips.filter(c => c.state === 'good').length;
  }

  /** Width of a domain bar: 100% is an equal part of what the chip should do. */
  domainWidth(chip: IChip, domain: number): number {
    const expected = this.expected / (chip.domains.length || 1);
    return expected > 0 ? Math.min(100, domain / expected * 100) : 0;
  }
}

@Component({
  selector: 'app-chips',
  templateUrl: './chips.component.html',
  standalone: false
})
export class ChipsComponent implements OnDestroy {
  /** This miner first, then the others of the swarm. */
  public miners: MinerChips[] = [new MinerChips('')];

  public readonly labels: Record<State, string> = {
    good: 'Good', some: 'Some errors', errors: 'Many errors', low: 'Low hashrate', off: 'Not hashing',
  };
  public readonly colors: Record<State, string> = {
    good: '#22c55e', some: '#f59e0b', errors: '#ef4444', low: '#f59e0b', off: '#ef4444',
  };

  private destroy$ = new Subject<void>();

  constructor(liveData: LiveDataService, http: HttpClient) {
    liveData.info$.pipe(takeUntil(this.destroy$)).subscribe(info => this.update(info, Date.now()));

    const others = this.swarmMiners();
    this.miners.push(...others);
    // Each miner is judged against its own error target
    // and shown with its own frequency per chip, which Keep tuned may change
    timer(0, TUNING_EVERY_MS).pipe(
      exhaustMap(() => forkJoin(this.miners.map(m =>
        http.get<any>(`${m.url}/api/autotune`).pipe(timeout(4000), catchError(() => of(undefined)))))),
      takeUntil(this.destroy$),
    ).subscribe(all => all.forEach((status, i) => {
      if (!status) return;
      const target = Number(status.keepTuned?.errorTarget);
      if (target >= 0.5 && target <= 10) this.miners[i].errorTarget = target;
      this.miners[i].offsets = Array.isArray(status.chipOffsets) ? status.chipOffsets.map(Number) : [];
    }));
    if (others.length) {
      timer(0, OTHERS_EVERY_MS).pipe(
        exhaustMap(() => forkJoin(others.map(m =>
          http.get<ISystemInfo>(`${m.url}/api/system/info`).pipe(timeout(4000), catchError(() => of(undefined)))))),
        takeUntil(this.destroy$),
      ).subscribe(infos => infos.forEach((info, i) => {
        if (info) others[i].update(info, Date.now());
        else others[i].unreachable = true;
      }));
    }
  }

  /** The other miners the Swarm page knows. */
  private swarmMiners(): MinerChips[] {
    let devices: any[] = [];
    try { devices = JSON.parse(localStorage.getItem(SWARM_DATA) || '[]') || []; } catch { }
    return devices
      .filter(d => d?.connectionAddress && d.connectionAddress !== window.location.hostname)
      .map(d => new MinerChips(String(d.hostname || d.connectionAddress).replace(/\.local$/i, ''), `http://${d.connectionAddress}`));
  }

  // This miner
  get info() { return this.miners[0].info; }
  get chips() { return this.miners[0].chips; }
  update(info: ISystemInfo, now: number) { this.miners[0].update(info, now); }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
