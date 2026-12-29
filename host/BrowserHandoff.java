// SPDX-License-Identifier: AGPL-3.0-only
package com.example.piliplus.browserprobe;

import java.util.concurrent.ThreadLocalRandom;

/** Main-thread-only ownership. A launch ticket is valid for one Activity and one media handle. */
final class BrowserHandoff {
    private Object pending, player;
    private long media;
    private long ticket;
    private boolean playerXr, uncertain;

    boolean request(Object browser, long handle) {
        if (browser == null || handle == 0 || blocksBrowser()) return false;
        pending = browser;
        media = handle;
        return true;
    }

    boolean pendingFor(Object browser) { return browser != null && pending == browser; }

    void cancel(Object browser) {
        if (!pendingFor(browser)) return;
        pending = null;
        media = 0;
    }

    long reserve(Object browser, long handle) {
        if (!pendingFor(browser)) return 0;
        if (uncertain || media != handle) {
            cancel(browser);
            return 0;
        }
        pending = null;
        do { ticket = ThreadLocalRandom.current().nextLong(); } while (ticket == 0);
        return ticket;
    }

    long ticket() { return ticket; }

    boolean claim(Object owner, long candidate, long handle) {
        if (uncertain || ticket == 0 || ticket != candidate || media != handle || player != null || owner == null) return false;
        player = owner;
        return true;
    }

    boolean revokeUnclaimed(long candidate) {
        if (ticket == 0 || ticket != candidate || player != null) return false;
        ticket = 0;
        media = 0;
        return true;
    }

    boolean beginPlayerXr(Object owner) {
        if (uncertain || playerXr || owner == null || player != owner) return false;
        playerXr = true;
        return true;
    }

    void endPlayerXr(Object owner) {
        if (owner != null && player == owner) playerXr = false;
    }

    boolean playerDestroyed(Object owner) {
        if (owner == null || player != owner) return false;
        if (playerXr) markUncertain();
        ticket = 0;
        media = 0;
        player = null;
        return true;
    }

    void markUncertain() { uncertain = true; }
    boolean blocksBrowser() { return uncertain || pending != null || ticket != 0; }
}
