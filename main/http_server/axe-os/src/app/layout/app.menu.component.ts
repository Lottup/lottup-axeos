import { Component, OnInit } from '@angular/core';
import { Observable } from 'rxjs';
import { LiveDataService } from '../services/live-data.service';
import { LayoutService } from './service/app.layout.service';
import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';

@Component({
    selector: 'app-menu',
    templateUrl: './app.menu.component.html',
    standalone: false
})
export class AppMenuComponent implements OnInit {
  public info$: Observable<ISystemInfo>;

  model: any[] = [];

  constructor(
    public layoutService: LayoutService,
    private liveDataService: LiveDataService,
    public i18n: LottupI18nService,
  ) {
    this.info$ = this.liveDataService.info$;
  }

  ngOnInit() {
    this.model = [
      {
        label: 'Menu',
        items: [
          { label: 'Dashboard', icon: 'pi pi-fw pi-home', routerLink: ['/'] },
          { label: 'Lottery', icon: 'pi pi-fw pi-ticket', routerLink: ['lottery'] },
          { label: 'Scoreboard', icon: 'pi pi-fw pi-trophy', routerLink: ['scoreboard'] },
          { label: 'Chips', icon: 'pi pi-fw pi-microchip', routerLink: ['chips'] },
          { label: 'History', icon: 'pi pi-fw pi-chart-line', routerLink: ['history'] },
          { label: 'Swarm', icon: 'pi pi-fw pi-sitemap', routerLink: ['swarm'] },
          { label: 'Logs', icon: 'pi pi-fw pi-list', routerLink: ['logs'] },
          { label: 'System', icon: 'pi pi-fw pi-wave-pulse', routerLink: ['system'] },
          { separator: true },

          { label: 'Pool', icon: 'pi pi-fw pi-server', routerLink: ['pool'] },
          { label: 'Network', icon: 'pi pi-fw pi-wifi', routerLink: ['network'] },
          { label: 'Theme', icon: 'pi pi-fw pi-palette', routerLink: ['design'] },
          { label: 'Settings', icon: 'pi pi-fw pi-cog', routerLink: ['settings'] },
          { label: 'Autotune', icon: 'pi pi-fw pi-sliders-h', routerLink: ['autotune'] },
          { label: 'Lottup settings', icon: 'pi pi-fw pi-bolt', routerLink: ['lottup'] },
          { label: 'Update', icon: 'pi pi-fw pi-sync', routerLink: ['update'] },
        ]
      }
    ];
  }
}
