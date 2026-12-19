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

  private poll?: Subscription;
  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient, private toastr: ToastrService) {}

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
