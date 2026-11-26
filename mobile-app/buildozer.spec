[app]
title = Locker NFC Test
package.name = lockernfc
package.domain = org.test
source.dir = .
source.include_exts = py,png,jpg,kv,atlas,xml,java
version = 0.1

requirements = python3,kivy,pyjnius

orientation = portrait
android.permissions = NFC
android.add_src = java

# Copy aid_list.xml into res/xml/ and register LockerHceService in AndroidManifest.xml
android.add_resources = aid_list.xml:xml/aid_list.xml
android:exported="true" android:permission="android.permission.BIND_NFC_SERVICE"><intent-filter><action android:name="android.nfc.cardemulation.action.HOST_APDU_SERVICE"/></intent-filter><meta-data android:name="android.nfc.cardemulation.host_apdu_service" android:resource="@xml/aid_list"/></service>

android.api = 33
android.minapi = 24
android.archs = arm64-v8a