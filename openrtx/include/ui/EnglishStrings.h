/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ENGLISHSTRINGS_H
#define ENGLISHSTRINGS_H

#include "ui/ui_strings.h"

const stringsTable_t englishStrings =
{
    // i18n: This should be the endonym for the language/locale; it is used in the locale selection menu
    .languageName      = N_("English"),
    .off               = N_("OFF"),
    .on                = N_("ON"),
    .banks             = N_("Banks"),
    .channels          = N_("Channels"),
    .contacts          = N_("Contacts"),
    .gps               = N_("GPS"),
    .settings          = N_("Settings"),
    .backupAndRestore  = N_("Backup & Restore"),
    .info              = N_("Info"),
    .about             = N_("About"),
    .display           = N_("Display"),
    .timeAndDate       = N_("Time & Date"),
    .fm                = N_("FM"),
    .m17               = N_("M17"),
    .dmr               = N_("DMR"),
    .defaultSettings   = N_("Default Settings"),
    .brightness        = N_("Brightness"),
    .contrast          = N_("Contrast"),
    .timer             = N_("Timer"),
    .gpsEnabled        = N_("GPS Enabled"),
    .gpsSetTime        = N_("GPS Set Time"),
    .UTCTimeZone       = N_("UTC Timezone"),
    .voice             = N_("Voice"),
    .level             = N_("Level"),
    .phonetic          = N_("Phonetic"),
    .beep              = N_("Beep"),
    .backup            = N_("Backup"),
    .restore           = N_("Restore"),
    .batteryVoltage    = N_("Bat. Voltage"),
    .batteryCharge     = N_("Bat. Charge"),
    .RSSI              = N_("RSSI"),
    .model             = N_("Model"),
    .band              = N_("Band"),
    .VHF               = N_("VHF"),
    .UHF               = N_("UHF"),
    .LCDType           = N_("LCD Type"),
    .Niccolo           = N_("Niccolo' IU2KIN"),
    .Silvano           = N_("Silvano IU2KWO"),
    .Federico          = N_("Federico IU2NUO"),
    .Fred              = N_("Fred IU2NRO"),
    .Joseph            = N_("Joseph VK7JS"),
    .allChannels       = N_("All channels"),
    .menu              = N_("Menu"),
    .gpsOff            = N_("GPS OFF"),
    .noFix             = N_("No Fix"),
    .fixLost           = N_("Fix Lost"),
    .error             = N_("ERROR"),
    .flashBackup       = N_("Flash Backup"),
    .connectToRTXTool  = N_("Connect to RTXTool"),
    .toBackupFlashAnd  = N_("to backup flash and"),
    .pressPTTToStart   = N_("press PTT to start."),
    .flashRestore      = N_("Flash Restore"),
    .toRestoreFlashAnd = N_("to restore flash and"),
    .openRTX           = N_("OpenRTX"),
    .gpsSettings       = N_("GPS Settings"),
    .m17settings       = N_("M17 Settings"),
    .callsign          = N_("Callsign"),
    .resetToDefaults   = N_("Reset to Defaults"),
    .toReset           = N_("To reset:"),
    .pressEnterTwice   = N_("Press Enter twice"),
    .macroMenu         = N_("Macro Menu"),
    .forEmergencyUse   = N_("For emergency use"),
    .pressAnyButton    = N_("press any button."),
    .accessibility     = N_("Accessibility"),
    .usedHeap          = N_("Used heap"),
    .broadcast         = N_("ALL"),
    .radioSettings     = N_("Radio Settings"),
    .offset            = N_("Offset"),
    .macroLatching     = N_("Macro Latch"),
    .noGps             = N_("No GPS"),
    .batteryIcon       = N_("Battery Icon"),
    .CTCSSTone         = N_("CTCSS Tone"),
    .CTCSSEn           = N_("CTCSS En."),
    .Encode            = N_("Encode"),
    .Decode            = N_("Decode"),
    .Both              = N_("Both"),
    .None              = N_("None"),
    .direction         = N_("Direction"),
    .step              = N_("Step"),
    .radio             = N_("Radio"),
    .CAN               = N_("CAN"),
    .canRxCheck        = N_("CAN RX Check"),
    .metaText          = N_("Meta Txt"),
    .messages          = N_("Messages"),
    .noMessages        = N_("No messages"),
    .newMessage        = N_("New Message"),
    .reply             = N_("Reply"),
    .send              = N_("Send"),
    .to                = N_("To"),
    .message           = N_("Message"),
    .squelch           = N_("Squelch"),
    // i18n: voice-operated transmit level
    .vox               = N_("Vox"),
    // i18n: how the top bar shows the battery, as an icon or a percentage
    .battery           = N_("Battery"),
    .icon              = N_("Icon"),
    .percent           = N_("Percent"),
    .theme             = N_("Theme"),
    // i18n: the default colour theme
    .standard          = N_("Standard"),
    .highContrast      = N_("High Contrast"),
    // i18n: how text is drawn, smooth or crisp
    .textStyle         = N_("Text"),
    // i18n: anti-aliased text
    .smooth            = N_("Smooth"),
    // i18n: text drawn with the pixel font, without anti-aliasing
    .crisp             = N_("Crisp"),
    // i18n: hardware version, keep it short
    .hwVersion         = N_("HW Ver"),
    .noChannels        = N_("No channels"),
    .noContacts        = N_("No contacts"),
    .enterBootloader   = N_("Restart into Loader"),
    .toLoader          = N_("The radio restarts into its update loader."),
    .resetSettings     = N_("Reset settings?"),
    .areYouSure        = N_("Are you sure?"),
    // i18n: key hint, keep the key names ENTER and ESC
    .hintOkCancel      = N_("ENTER=OK  ESC=cancel"),
    // i18n: key hint, keep the key names ENTER and ESC
    .hintConfirmReset  = N_("ENTER=RESET  ESC=back"),
    // i18n: key hint, keep the key name ENTER
    .hintSet           = N_("ENTER=set"),
    // i18n: spoken only, when the character picker opens
    .pickCharacter     = N_("Pick a character"),
    // i18n: keypad hint, keep the key names; one line on a 160 px screen
    .hintKeypadClear   = N_("2-9 *:del 0:sp   #:clear"),
    // i18n: keypad hint, keep the key names; one line on a 128 px screen
    .hintKeypadClearShort = N_("2-9 *:del  #:clr"),
    // i18n: keypad hint, keep the key names; one line on a 160 px screen
    .hintKeypadSpace   = N_("2-9:type  *:del  #:space"),
    // i18n: keypad hint, keep the key names; one line on a 128 px screen
    .hintKeypadSpaceShort = N_("2-9 *:del #sp"),
    // i18n: key hint, keep the key names and the \xEF\x95\x9A backspace glyph
    .hintArrows        = N_("Up/Dn:char (\xEF\x95\x9A del)  L/R:move"),
    .volume            = N_("Volume"),
    // i18n: radio mode, such as FM or M17
    .mode              = N_("Mode"),
    // i18n: the typed frequency is outside the radio's bands
    .outOfBand         = N_("OUT OF BAND"),
    // i18n: asks for the receive frequency to be typed
    .enterRx           = N_("ENTER RX"),
    // i18n: asks for the transmit frequency to be typed
    .enterTx           = N_("ENTER TX"),
    // i18n: key hint, keep the key names; one line on a 128 px screen
    .hintArrowsShort   = N_("Up/Dn L/R"),
    // i18n: key hint for a radio with only a knob, ENTER and ESC; keep the
    // key name ENTER; one line on a 128 px screen
    .hintKnob          = N_("Knob:char ENTER:next hold:OK"),
    // i18n: time and date entry fields, in this fixed order
    .hintDateTime      = N_("dd/mm/yy hh:mm"),
    .timer5s           = N_("5 s"),
    .timer10s          = N_("10 s"),
    .timer15s          = N_("15 s"),
    .timer20s          = N_("20 s"),
    .timer25s          = N_("25 s"),
    .timer30s          = N_("30 s"),
    .timer1min         = N_("1 min"),
    .timer2min         = N_("2 min"),
    .timer3min         = N_("3 min"),
    .timer4min         = N_("4 min"),
    .timer5min         = N_("5 min"),
    .timer15min        = N_("15 min"),
    .timer30min        = N_("30 min"),
    .timer45min        = N_("45 min"),
    .timer1hour        = N_("1 hour"),
    // i18n: GPS screen, the Maidenhead locator, keep it short
    .locator           = N_("QTH"),
    // i18n: GPS screen, altitude, keep it short
    .altitudeShort     = N_("ALT"),
    // i18n: GPS screen, speed, keep it short
    .speedShort        = N_("SPD"),
    // i18n: unit symbol of the altitude
    .metres            = N_("m"),
    // i18n: unit symbol of the speed
    .kmPerHour         = N_("km/h"),
    // i18n: spoken for the delete slot of a text field
    .deleteChar        = N_("Delete"),
    // i18n: home screen, marks the free-tuning mode as opposed to a memory
    // channel number; keep it short
    .VFO               = N_("VFO"),
    // i18n: receive, on the signal meter and the frequency entry; keep it
    // short
    .RX                = N_("RX"),
    // i18n: transmit, on the signal meter and the frequency entry; keep it
    // short
    .TX                = N_("TX"),
    // i18n: home screen, tags the sub-audio tone of the channel; keep it short
    .CTCSS             = N_("CTCSS"),
    // i18n: spoken when the time and date entry reaches the time; the time
    // fields of the time and date entry hint, in the same letters
    .timeFields        = N_("hh:mm"),
    // i18n: narrow FM, the 12.5 kHz channel bandwidth; keep it short
    .nfm               = N_("NFM"),
    // i18n: compass point and hemisphere on the GPS screen, one letter
    .north             = N_("N"),
    // i18n: compass point and hemisphere on the GPS screen, one letter
    .east              = N_("E"),
    // i18n: compass point and hemisphere on the GPS screen, one letter
    .south             = N_("S"),
    // i18n: compass point and hemisphere on the GPS screen, one letter
    .west              = N_("W"),
    // i18n: touch button confirming what the screen asks
    .ok                = N_("OK"),
    // i18n: touch button resetting the settings to their defaults
    .reset             = N_("Reset"),
    // i18n: touch button opening the entry of a new value, as the time
    .set               = N_("Set"),
    // i18n: M17 settings row, the internet reflector the radio links to
    .reflector         = N_("Reflector"),
    // i18n: M17 settings row, the module (room) of the reflector, a letter
    .module            = N_("Module"),
    // i18n: M17 settings row, the state of the link to the reflector
    .link              = N_("Link"),
    // i18n: state of the reflector link, waiting for the reflector to answer
    .linkConnecting    = N_("Connecting"),
    // i18n: state of the reflector link, linked to the module
    .linkUp            = N_("Linked"),
    // i18n: state of the reflector link, the reflector refused it
    .linkRefused       = N_("Refused"),
    // i18n: display settings row, both tuners of a two-receiver radio on
    // the screen and receiving, or the selected one alone
    .dualRx            = N_("Dual RX"),
    .p25               = N_("P25"),
    // i18n: DMR and P25 talkgroup, prefixes its number; keep it short
    .talkgroupShort    = N_("TG"),
    // i18n: DMR and P25 radio ID, prefixes its number; keep it short
    .idShort           = N_("ID"),
    // i18n: DMR timeslot, keep it short
    .timeslotShort     = N_("TS"),
    // i18n: DMR colour code, keep it short
    .colorCodeShort    = N_("CC"),
    // i18n: P25 network access code
    .NAC               = N_("NAC"),
    // i18n: this radio's own DMR or P25 ID
    .radioId           = N_("Radio ID"),
    .talkgroup         = N_("Talkgroup"),
    // i18n: DMR colour code
    .colorCode         = N_("Color Code"),
    // i18n: DMR timeslot
    .timeslot          = N_("Timeslot"),
    // i18n: DMR call to a talkgroup or to one radio
    .callType          = N_("Call Type"),
    // i18n: a DMR call to a talkgroup
    .groupCall         = N_("Group"),
    // i18n: a DMR call to one radio
    .privateCall       = N_("Private"),
    // i18n: receive calls to any talkgroup, not only ours
    .allCalls          = N_("All Calls"),
    // i18n: play only P25 calls to our talkgroup or ID
    .tgRxCheck         = N_("TG RX Check"),
    // i18n: a P25 call is encrypted, shown before its algorithm ID; keep
    // it short
    .encryptedShort    = N_("ENC"),
    // i18n: send our callsign to DMR receivers as the talker alias
    .talkerAlias       = N_("Talker Alias"),
    // i18n: a P25 emergency call, shown before its addresses; keep it
    // short
    .emergencyShort    = N_("EMRG"),
    // i18n: P25 emergency state: our calls go out as emergency calls
    .emergency         = N_("Emergency"),
    // i18n: P25 trunking: off, watch the control channel, or follow calls
    .trunking          = N_("Trunking"),
    // i18n: P25 trunking: show the control channel, follow no calls
    .trunkWatch        = N_("Watch"),
    // i18n: P25 trunking: retune to the calls granted on the control channel
    .trunkFollow       = N_("Follow"),
    // i18n: set the clock from the time a P25 trunking system broadcasts
    .networkTime       = N_("Network Time"),
    // i18n: P25 receive modulation, C4FM or CQPSK
    .modulation        = N_("Modulation"),
    // i18n: P25 modulation name, constant envelope 4-level FM; usually
    // kept as is
    .c4fm              = N_("C4FM"),
    // i18n: P25 modulation name, used by simulcast (LSM) systems; usually
    // kept as is
    .cqpsk             = N_("CQPSK"),
    // i18n: the D-STAR digital mode, as JARL names it
    .dstar             = N_("D-STAR"),
    // i18n: tag of a channel worked directly, no repeater, on the main
    // screen; keep it short
    .simplexShort      = N_("DIR"),
    // i18n: D-STAR settings row, the letters sent after the callsign
    .suffix            = N_("Suffix"),
    // i18n: D-STAR: this radio's callsign and suffix, "my callsign"
    .dstarMy           = N_("MY"),
    // i18n: D-STAR: the station or command called, "your callsign"
    .dstarUr           = N_("UR"),
    // i18n: D-STAR: the repeater reached, "repeater 1"
    .dstarRpt1         = N_("RPT1"),
    // i18n: D-STAR: the gateway of the repeater, "repeater 2"
    .dstarRpt2         = N_("RPT2"),
    // i18n: D-STAR, DMR and P25 settings row: direct to stations, or
    // through a repeater
    .route             = N_("Route"),
    // i18n: D-STAR route and DMR/P25 access: straight to the other station
    .direct            = N_("Direct"),
    // i18n: D-STAR route and DMR/P25 access: through a repeater
    .repeater          = N_("Repeater"),
    // i18n: tag of a channel worked through a repeater; keep it short
    .repeaterShort     = N_("RPT"),
    // i18n: menu entry and title: the stations heard, newest first
    .lastHeard         = N_("Last Heard"),
    // i18n: the list of stations heard is empty
    .nothingHeard      = N_("Nothing heard"),
    // i18n: D-STAR UR command: unlink the repeater from its reflector
    .unlink            = N_("Unlink"),
    // i18n: D-STAR UR command: the echo test, the repeater plays us back
    .echo              = N_("Echo"),
    // i18n: the APRS mode and its menu entry, as the protocol is called; usually kept as is
    .aprs              = N_("APRS"),
    // i18n: APRS: menu entry and title, the stations heard, newest first
    .stations          = N_("Stations"),
    // i18n: APRS: the list of stations heard is empty
    .noStations        = N_("No stations heard"),
    // i18n: APRS: send our position now
    .beaconNow         = N_("Beacon Now"),
    // i18n: APRS settings row: how our position is sent
    .beacon            = N_("Beacon"),
    // i18n: APRS beacon: only when asked
    .beaconManual      = N_("Manual"),
    // i18n: APRS beacon: at a fixed interval; also the row of that interval
    .beaconInterval    = N_("Interval"),
    // i18n: APRS beacon: SmartBeaconing, more often while moving and turning
    .beaconSmart       = N_("Smart"),
    // i18n: APRS settings row: the number after our callsign, 0 to 15
    .ssid              = N_("SSID"),
    // i18n: APRS settings row: the map icon of our station
    .symbol            = N_("Symbol"),
    // i18n: APRS settings row: the text sent with our position
    .comment           = N_("Comment"),
    // i18n: APRS settings row: the digipeaters that relay us, e.g. WIDE1-1,WIDE2-1
    .path              = N_("Path"),
    // i18n: APRS settings row: where our position comes from, GPS or fixed
    .position          = N_("Position"),
    // i18n: APRS settings row: a position typed in, latitude and longitude
    .fixedPosition     = N_("Fixed"),
    // i18n: APRS settings: put this tuner on the APRS frequency, in APRS mode
    .tuneAprs          = N_("Tune to APRS"),
    // i18n: APRS: no GPS fix and no fixed position to beacon
    .noPosition        = N_("No position"),
    // i18n: APRS: how long ago our position was sent
    .lastBeacon        = N_("Last Beacon"),
    // i18n: APRS: our position was never sent
    .never             = N_("Never"),
    // i18n: message status: the station acknowledged it
    .delivered         = N_("Delivered"),
    // i18n: message status: sent, no acknowledgement expected or yet
    .sent              = N_("Sent"),
    // i18n: message status: waiting to go out
    .sending           = N_("Sending"),
    // i18n: message status: sent several times, never acknowledged
    .noAck             = N_("No ack"),
    // i18n: message status: the station refused it
    .rejected          = N_("Rejected"),
    // i18n: message status: it could not be sent
    .failed            = N_("Failed"),
    // i18n: APRS station detail: how far it is from us
    .distance          = N_("Distance"),
    // i18n: APRS station detail: how long ago it was heard
    .heardAgo          = N_("Heard"),
    // i18n: APRS station detail and settings: a frequency, in MHz
    .frequency         = N_("Frequency"),
};
#endif  // ENGLISHSTRINGS_H
