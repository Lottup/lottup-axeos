import { Component, OnDestroy } from '@angular/core';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Subject, Subscription, catchError, of, switchMap, takeUntil, timer } from 'rxjs';
import { ToastrService } from 'ngx-toastr';

// Lottup AxeOS: check GitHub for a newer Lottup AxeOS release and install it.

interface ICheck {
  current: string;
  latest?: string;
  newer?: boolean;
  installable?: boolean;
  devBuild?: boolean;
  publishedAt?: string;
  notesUrl?: string;
  error?: string;
}

interface IAutoUpdates {
  autoCheck: boolean;
  autoInstall: boolean;
  installTime: number;
  pending?: string;
}

interface IStatus {
  state: 'idle' | 'downloading' | 'verifying' | 'done' | 'error';
  progress: number;
  message: string;
}

@Component({
  selector: 'app-lottup-update',
  templateUrl: './lottup-update.component.html',
  standalone: false
})
export class LottupUpdateComponent implements OnDestroy {
  public check?: ICheck;
  public status?: IStatus;
  public checking = false;
  public auto?: IAutoUpdates;
  public installTime = '04:00';
  public savingAuto = false;

  private poll?: Subscription;
  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient, private toastr: ToastrService) {
    this.http.get<{ updates?: IAutoUpdates }>('/api/lottup/settings').subscribe({
      next: s => { if (s.updates) this.setAuto(s.updates); },
      error: () => {},
    });
  }

  private setAuto(u: IAutoUpdates) {
    this.auto = { ...u };
    this.installTime = `${String(Math.floor(u.installTime / 60)).padStart(2, '0')}:${String(u.installTime % 60).padStart(2, '0')}`;
  }

  saveAuto() {
    if (!this.auto) return;
    const [h, m] = (this.installTime || '04:00').split(':').map(Number);
    this.savingAuto = true;
    this.http.post<{ updates?: IAutoUpdates }>('/api/lottup/settings', {
      updates: { autoCheck: this.auto.autoCheck, autoInstall: this.auto.autoCheck && this.auto.autoInstall, installTime: (h || 0) * 60 + (m || 0) },
    }).subscribe({
      next: s => { this.savingAuto = false; if (s.updates) this.setAuto(s.updates); this.toastr.success('Saved'); },
      error: (err: HttpErrorResponse) => {
        this.savingAuto = false;
        this.toastr.error(typeof err.error === 'string' && err.error ? err.error : 'Could not save');
      },
    });
  }

  get installing(): boolean {
    return this.status?.state === 'downloading' || this.status?.state === 'verifying' || this.status?.state === 'done';
  }

  checkNow() {
    this.checking = true;
    this.http.get<ICheck>('/api/lottup/update/check').subscribe({
      next: c => { this.checking = false; this.check = c; },
      error: () => { this.checking = false; this.toastr.error('Could not check for updates'); },
    });
  }

  install() {
    this.http.post<IStatus>('/api/lottup/update/install', {}).subscribe({
      next: s => { this.status = s; this.startPolling(); },
      error: (err: HttpErrorResponse) => this.toastr.error(typeof err.error === 'string' && err.error ? err.error : 'Could not start the update'),
    });
  }

  private startPolling() {
    this.poll?.unsubscribe();
    this.poll = timer(1000, 1500).pipe(
      switchMap(() => this.http.get<IStatus>('/api/lottup/update/status').pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(s => {
      if (s) {
        this.status = s;
        if (s.state === 'error') this.poll?.unsubscribe();
      } else if (this.status?.state === 'done' || this.status?.state === 'verifying') {
        // The miner is restarting
        this.status = { state: 'done', progress: 100, message: 'Restarting, the page will reload when the miner is back.' };
        this.waitForRestart();
      }
    });
  }

  private waitForRestart() {
    this.poll?.unsubscribe();
    this.poll = timer(5000, 3000).pipe(
      switchMap(() => this.http.get('/api/system/info').pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(info => {
      if (info) window.location.reload();
    });
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
