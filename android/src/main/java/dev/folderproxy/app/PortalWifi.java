package dev.folderproxy.app;

import android.net.*;
import android.os.Handler;
import java.util.LinkedHashMap;
import java.util.Map;

// Observe physical Wi-Fi even while cellular or our VPN is the default.
// All callbacks and close() run on the service's main looper.
final class PortalWifi extends ConnectivityManager.NetworkCallback {
    private final ConnectivityManager manager;
    private final Map<Network,Integer> links=new LinkedHashMap<>();
    private boolean closed;

    PortalWifi(ConnectivityManager manager,Handler handler) {
        this.manager=manager;
        NetworkRequest request=new NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
                .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build();
        try {
            manager.registerNetworkCallback(request,this,handler);
        } catch(RuntimeException unavailable) {
            closed=true; // A missing observer must not stop ordinary VPN routing.
        }
    }

    @Override public void onCapabilitiesChanged(Network network,NetworkCapabilities caps) {
        if(closed)return;
        int rank=caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_CAPTIVE_PORTAL)?3:
                caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)?2:1;
        if(!Integer.valueOf(rank).equals(links.put(network,rank)))update();
    }

    @Override public void onLost(Network network) {
        if(!closed && links.remove(network)!=null)update();
    }

    private void update() {
        long handle=0;
        int best=0;
        for(Map.Entry<Network,Integer> entry:links.entrySet()){
            if(entry.getValue()>=best){
                handle=entry.getKey().getNetworkHandle();
                best=entry.getValue();
            }
        }
        Core.call(11,Long.toUnsignedString(handle),best==3 || best==1?1:0);
    }

    void close() {
        if(closed)return;
        closed=true;
        links.clear();
        update();
        try { manager.unregisterNetworkCallback(this); } catch(RuntimeException ignored) {}
    }
}
