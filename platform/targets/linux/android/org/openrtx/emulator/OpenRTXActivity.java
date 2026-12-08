/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package org.openrtx.emulator;

import android.Manifest;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.location.OnNmeaMessageListener;
import android.os.BatteryManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.KeyEvent;

import org.libsdl.app.SDLActivity;

/**
 * SDL activity that gives the phone's hardware to the radio: its volume,
 * camera and back keys, which SDL leaves to Android, its battery charge and
 * its GNSS receiver.
 */
public class OpenRTXActivity extends SDLActivity {

    /** Id of the location permission request. */
    private static final int REQUEST_LOCATION = 1;

    /** Time between two position fixes, in ms. */
    private static final long FIX_PERIOD_MS = 1000;

    /** The radio asks for the receiver to run. */
    private static boolean gpsWanted = false;

    /** The receiver runs. */
    private boolean gpsRunning = false;

    /**
     * Pass a press or release of a hardware key to the radio.
     *
     * @param keyCode Android key code.
     * @param down true for a press, false for a release.
     */
    private static native void nativeHardKey(int keyCode, boolean down);

    /**
     * Pass the charge of the battery to the radio.
     *
     * @param percent charge in percent.
     */
    private static native void nativeBattery(int percent);

    /**
     * Pass an NMEA sentence of the GNSS receiver to the radio.
     *
     * @param sentence the sentence.
     */
    private static native void nativeNmea(String sentence);

    private final BroadcastReceiver batteryReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            final int level = intent.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
            final int scale = intent.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
            if ((level >= 0) && (scale > 0)) {
                nativeBattery((level * 100) / scale);
            }
        }
    };

    private final OnNmeaMessageListener nmeaListener =
            new OnNmeaMessageListener() {
        @Override
        public void onNmeaMessage(String message, long timestamp) {
            nativeNmea(message);
        }
    };

    /** The receiver only makes sentences while something asks for fixes. */
    private final LocationListener fixListener = new LocationListener() {
        @Override
        public void onLocationChanged(Location location) {
        }

        @Override
        public void onStatusChanged(String provider, int status, Bundle extras) {
        }

        @Override
        public void onProviderEnabled(String provider) {
        }

        @Override
        public void onProviderDisabled(String provider) {
        }
    };

    /**
     * Turn the GNSS receiver on or off, called by the radio from its own
     * threads. The first time, Android asks the user for the permission.
     *
     * @param enabled true to turn it on.
     */
    public static void setGpsEnabled(final boolean enabled) {
        new Handler(Looper.getMainLooper()).post(new Runnable() {
            @Override
            public void run() {
                gpsWanted = enabled;
                if (mSingleton instanceof OpenRTXActivity) {
                    ((OpenRTXActivity) mSingleton).syncGps(true);
                }
            }
        });
    }

    /**
     * Start or stop the receiver as the radio last asked.
     *
     * @param mayAsk true to ask for the location permission if it is missing.
     */
    private void syncGps(boolean mayAsk) {
        final LocationManager manager =
                (LocationManager) getSystemService(Context.LOCATION_SERVICE);

        if (!gpsWanted || isFinishing()) {
            if (gpsRunning) {
                manager.removeNmeaListener(nmeaListener);
                manager.removeUpdates(fixListener);
                gpsRunning = false;
            }
            return;
        }

        if (gpsRunning) {
            return;
        }
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                != PackageManager.PERMISSION_GRANTED) {
            if (mayAsk) {
                requestPermissions(new String[] {
                    Manifest.permission.ACCESS_FINE_LOCATION
                }, REQUEST_LOCATION);
            }
            return;
        }
        if (!manager.getAllProviders().contains(LocationManager.GPS_PROVIDER)) {
            return;
        }

        manager.requestLocationUpdates(LocationManager.GPS_PROVIDER,
                FIX_PERIOD_MS, 0.0f, fixListener);
        manager.addNmeaListener(nmeaListener);
        gpsRunning = true;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (!mBrokenLibraries) {
            registerReceiver(batteryReceiver,
                    new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        }
    }

    @Override
    protected void onDestroy() {
        if (!mBrokenLibraries) {
            unregisterReceiver(batteryReceiver);
            gpsWanted = false;
            syncGps(false);
        }
        super.onDestroy();
    }

    @Override
    public void onRequestPermissionsResult(int requestCode,
            String[] permissions, int[] grantResults) {
        if (requestCode == REQUEST_LOCATION) {
            /* Denied, the receiver stays off: do not ask again. */
            syncGps(false);
            return;
        }
        super.onRequestPermissionsResult(requestCode, permissions,
                grantResults);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        final int keyCode = event.getKeyCode();
        if ((keyCode != KeyEvent.KEYCODE_VOLUME_UP)
                && (keyCode != KeyEvent.KEYCODE_VOLUME_DOWN)
                && (keyCode != KeyEvent.KEYCODE_CAMERA)
                && (keyCode != KeyEvent.KEYCODE_BACK)) {
            return super.dispatchKeyEvent(event);
        }

        /* A held key repeats its press; only the first one counts. */
        if (mBrokenLibraries) {
            return false;
        }
        if ((event.getAction() == KeyEvent.ACTION_DOWN)
                && (event.getRepeatCount() == 0)) {
            nativeHardKey(keyCode, true);
        } else if (event.getAction() == KeyEvent.ACTION_UP) {
            nativeHardKey(keyCode, false);
        }
        return true;
    }
}
