package org.test.lockernfc;

import android.nfc.cardemulation.HostApduService;
import android.os.Bundle;
import java.nio.charset.StandardCharsets;

public class LockerHceService extends HostApduService {
    public static volatile String selectedDoor = "0";

    private static final byte[] SW_OK = {(byte) 0x90, 0x00};
    private static final byte[] SW_UNKNOWN = {0x6A, (byte) 0x82};

    @Override
    public byte[] processCommandApdu(byte[] commandApdu, Bundle extras) {
        if (commandApdu != null && commandApdu.length >= 4 &&
            commandApdu[0] == 0x00 &&
            commandApdu[1] == (byte) 0xA4 &&
            commandApdu[2] == 0x04 &&
            commandApdu[3] == 0x00) {

            byte[] doorBytes = selectedDoor.getBytes(StandardCharsets.US_ASCII);
            byte[] response = new byte[doorBytes.length + 2];
            System.arraycopy(doorBytes, 0, response, 0, doorBytes.length);
            response[doorBytes.length] = SW_OK[0];
            response[doorBytes.length + 1] = SW_OK[1];
            return response;
        }
        return SW_UNKNOWN;
    }

    @Override
    public void onDeactivated(int reason) {
    }
}
