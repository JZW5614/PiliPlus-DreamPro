package com.example.piliplus.browserprobe;

public final class BrowserHandoffTest {
    private static void check(boolean ok, String label) {
        if (!ok) throw new AssertionError(label);
    }

    public static void main(String[] args) {
        Object browser = new Object(), anotherBrowser = new Object(), player = new Object(), stale = new Object();
        BrowserHandoff h = new BrowserHandoff();
        check(!h.blocksBrowser() && !h.beginPlayerXr(player), "start with browser only");
        check(!h.request(browser, 0) && h.request(browser, 51) && h.blocksBrowser(), "request pins live media");
        check(!h.request(browser, 51) && !h.claim(player, 0, 51), "double request or claim during drain");
        check(h.reserve(anotherBrowser, 51) == 0 && h.pendingFor(browser), "stale browser worker cannot transfer");
        check(h.reserve(browser, 52) == 0 && !h.blocksBrowser(), "media changed during drain");

        check(h.request(browser, 52), "new media request");
        h.cancel(browser);
        check(h.reserve(browser, 52) == 0 && !h.blocksBrowser(), "browser pause cancels launch");
        check(h.request(browser, 52), "request after resume");
        long expired = h.reserve(browser, 52);
        check(expired != 0 && h.revokeUnclaimed(expired) && !h.blocksBrowser(), "expired launch unblocks browser");
        check(h.request(browser, 52), "request after timeout");
        long ticket = h.reserve(browser, 52);
        check(ticket != 0 && ticket != expired && !h.claim(stale, expired, 52) && !h.claim(stale, ticket, 53),
                "reject stale Intent or replaced media");
        check(h.claim(player, ticket, 52) && !h.claim(stale, ticket, 52) && !h.revokeUnclaimed(ticket), "claim once");
        check(h.beginPlayerXr(player) && !h.beginPlayerXr(player) && h.blocksBrowser(), "only one player XR create");
        h.endPlayerXr(stale);
        check(!h.beginPlayerXr(player) && !h.playerDestroyed(stale), "foreign callbacks do not release");
        h.endPlayerXr(player);
        check(h.blocksBrowser() && h.beginPlayerXr(player), "pause cleanup keeps the Activity lease; resume may recreate");
        h.endPlayerXr(player);
        check(h.playerDestroyed(player) && !h.blocksBrowser(), "return only after XR cleanup and Activity destroy");

        check(h.request(browser, 53), "new movie after returning");
        ticket = h.reserve(browser, 53);
        check(h.claim(player, ticket, 53) && h.beginPlayerXr(player) && h.playerDestroyed(player)
                && h.blocksBrowser() && !h.request(browser, 54), "unproven player cleanup fails closed");
        BrowserHandoff brokenBrowser = new BrowserHandoff();
        check(brokenBrowser.request(browser, 55), "browser drain requested");
        brokenBrowser.markUncertain();
        check(brokenBrowser.reserve(browser, 55) == 0 && brokenBrowser.blocksBrowser(), "unproven browser cleanup fails closed");
        System.out.println("BrowserHandoff: normal round trip and failure/late callback cases passed");
    }
}
