import 'chartjs-adapter-moment';

import { CommonModule, HashLocationStrategy, LocationStrategy } from '@angular/common';
import { provideHttpClient } from '@angular/common/http';
import { NgModule } from '@angular/core';
import { FormsModule, ReactiveFormsModule } from '@angular/forms';
import { BrowserModule } from '@angular/platform-browser';
import { BrowserAnimationsModule } from '@angular/platform-browser/animations';
import { ToastrModule } from 'ngx-toastr';
import { TooltipDirective } from './directives/tooltip.directive';
import { CheckboxComponent } from './components/checkbox/checkbox.component';
import { RadioButtonComponent } from './components/radio-button/radio-button.component';
import { SliderComponent } from './components/slider/slider.component';
import { AppChartComponent } from './components/chart/app-chart.component';
import { DropdownComponent } from './components/dropdown/dropdown.component';
import { ProgressbarComponent } from './components/progressbar/progressbar.component';

import { AppRoutingModule } from './app-routing.module';
import { AppComponent } from './app.component';
import { Api } from './generated/api';
import { ApiConfiguration } from './generated/api-configuration';
import { EditComponent } from './components/edit/edit.component';
import { PoolComponent } from './components/pool/pool.component';
import { NetworkEditComponent } from './components/network-edit/network.edit.component';
import { HomeComponent } from './components/home/home.component';
import { ModalComponent } from './components/modal/modal.component';
import { TooltipIconComponent } from './components/tooltip-icon/tooltip-icon.component';
import { TooltipTextIconComponent } from './components/tooltip-text-icon/tooltip-text-icon.component';
import { ConfettiComponent } from './components/confetti/confetti.component';
import { SnowflakesComponent } from './components/snowflakes/snowflakes.component';
import { LogsComponent } from './components/logs/logs.component';
import { SystemComponent } from './components/system/system.component';
import { UpdateComponent } from './components/update/update.component';
import { NetworkComponent } from './components/network/network.component';
import { SettingsComponent } from './components/settings/settings.component';
import { SwarmComponent } from './components/swarm/swarm.component';
import { SwarmTuningComponent } from './components/swarm-tuning/swarm-tuning.component';
import { ScoreboardComponent } from './components/scoreboard/scoreboard.component';
import { AutotuneComponent } from './components/autotune/autotune.component';
import { LotteryComponent } from './components/lottery/lottery.component';
import { ChipsComponent } from './components/chips/chips.component';
import { HistoryComponent } from './components/history/history.component';
import { HistoryCompareComponent } from './components/history-compare/history-compare.component';
import { LottupSettingsComponent } from './components/lottup-settings/lottup-settings.component';
import { LottupUpdateComponent } from './components/lottup-update/lottup-update.component';
import { EventDiaryComponent } from './components/event-diary/event-diary.component';
import { ThemeConfigComponent } from './components/design/theme-config.component';
import { LostTicketsComponent } from './components/lost-tickets/lost-tickets.component';
import { DesignComponent } from './components/design/design.component';
import { AppLayoutModule } from './layout/app.layout.module';
import { ANSIPipe } from './pipes/ansi.pipe';
import { DateAgoPipe } from './pipes/date-ago.pipe';
import { LottupDatePipe } from './pipes/lottup-date.pipe';
import { LottupNumberPipe } from './pipes/lottup-number.pipe';
import { HashSuffixPipe } from './pipes/hash-suffix.pipe';
import { DiffSuffixPipe } from './pipes/diff-suffix.pipe';
import { AddressPipe } from './pipes/address.pipe';
import { SatsPipe } from './pipes/sats.pipe';
import { HeatmapLightnessPipe } from './pipes/heatmap-lightness.pipe';
import { DialogService, DialogListComponent } from './services/dialog.service';

const components = [
  AppComponent,
  NetworkEditComponent,
  HomeComponent,
  ModalComponent,
  TooltipIconComponent,
  TooltipTextIconComponent,
  ConfettiComponent,
  SnowflakesComponent,
  NetworkComponent,
  LogsComponent,
  SystemComponent,
  UpdateComponent,
  PoolComponent
];

@NgModule({
  declarations: [
    ...components,

    SwarmComponent,
    SwarmTuningComponent,
    ScoreboardComponent,
    AutotuneComponent,
    LotteryComponent,
    ChipsComponent,
    HistoryComponent,
    HistoryCompareComponent,
    LottupSettingsComponent,
    LottupUpdateComponent,
    EventDiaryComponent,
    ThemeConfigComponent,
    LostTicketsComponent,
    DesignComponent,
    DialogListComponent
  ],
  imports: [
    BrowserModule,
    AppRoutingModule,
    ReactiveFormsModule,
    FormsModule,
    ToastrModule.forRoot({
      positionClass: 'toast-bottom-right'
    }),
    BrowserAnimationsModule,
    CommonModule,
    AppLayoutModule,
    TooltipDirective,
    CheckboxComponent,
    DropdownComponent,
    RadioButtonComponent,
    SliderComponent,
    AppChartComponent,
    EditComponent,
    SettingsComponent,
    ProgressbarComponent,
    ANSIPipe,
    DateAgoPipe,
    LottupDatePipe,
    LottupNumberPipe,
    HashSuffixPipe,
    DiffSuffixPipe,
    AddressPipe,
    SatsPipe,
    HeatmapLightnessPipe,
  ],
  providers: [
    { provide: LocationStrategy, useClass: HashLocationStrategy },
    { provide: ApiConfiguration, useValue: { rootUrl: '' } },
    Api,
    DialogService,
    provideHttpClient()
  ],
  bootstrap: [AppComponent]
})
export class AppModule { }
