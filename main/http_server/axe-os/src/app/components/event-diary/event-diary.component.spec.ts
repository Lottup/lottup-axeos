import { ComponentFixture, TestBed, discardPeriodicTasks, fakeAsync, tick } from '@angular/core/testing';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';

import { EventDiaryComponent, IEvent } from './event-diary.component';
import { LottupDatePipe } from 'src/app/pipes/lottup-date.pipe';

describe('EventDiaryComponent', () => {
  let fixture: ComponentFixture<EventDiaryComponent>;

  const show = (events: IEvent[]) => {
    fixture = TestBed.createComponent(EventDiaryComponent);
    tick();
    TestBed.inject(HttpTestingController).expectOne('/api/lottup/events').flush({ events });
    fixture.detectChanges();
    discardPeriodicTasks();
    return fixture.nativeElement.textContent.replace(/\s+/g, ' ');
  };

  beforeEach(() => TestBed.configureTestingModule({
    declarations: [EventDiaryComponent],
    imports: [LottupDatePipe],
    providers: [provideHttpClient(), provideHttpClientTesting()],
  }));

  it('tells a power cut from a crash, and how long it lasted', fakeAsync(() => {
    const text = show([
      { time: 1766600000, type: 'updated', text: 'v2.15.4-lottup.6' },
      { time: 1766500000, type: 'boot', reason: 'crash', offSeconds: 0 },
      { time: 1766400000, type: 'boot', reason: 'power', offSeconds: 11 * 3600 },
      { time: 1766300000, type: 'backupPool' },
    ]);
    expect(text).toContain('Now running v2.15.4-lottup.6');
    expect(text).toContain('Restarted after a crash');
    expect(text).toContain('Power came onOff for about 11 h');
    expect(text).toContain('Switched to the backup pool');
    expect(text.match(/Off for/g).length).toBe(1);
  }));

  it('says which setting changed, without showing secrets', fakeAsync(() => {
    const text = show([
      { time: 1766600000, type: 'setting', name: 'frequency', from: '525', to: '600' },
      { time: 1766600000, type: 'setting', name: 'pools 0.password', from: '', to: '' },
      { time: 1766600000, type: 'setting', name: 'pools 1.url', from: '', to: 'a-very-long-pool-addres' },
    ]);
    expect(text).toContain('Setting changed: frequency from 525 to 600');
    expect(text).toMatch(/Setting changed: pools 0\.password(?! from)/);
    expect(text).toContain('Setting changed: pools 1.url from empty to a-very-long-pool-addres…');
  }));

  it('starts with the newest 15', fakeAsync(() => {
    show(Array.from({ length: 40 }, (_, i) => ({ time: 1766600000 - i * 1000, type: 'paused' })));
    expect(fixture.nativeElement.querySelectorAll('li').length).toBe(15);
    fixture.nativeElement.querySelector('button').click();
    fixture.detectChanges();
    expect(fixture.nativeElement.querySelectorAll('li').length).toBe(40);
  }));

  it('says so when nothing happened yet', fakeAsync(() => {
    expect(show([])).toContain('Nothing yet.');
  }));
});
