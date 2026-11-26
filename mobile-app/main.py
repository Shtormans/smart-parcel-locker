import base64
import hashlib
import hmac
import json
from kivy.app import App
from kivy.uix.boxlayout import BoxLayout
from kivy.uix.gridlayout import GridLayout
from kivy.uix.button import Button
from kivy.uix.label import Label
from kivy.utils import platform

# --- TEST CONFIGURATION (Match these with your backend server) ---
JWT_SECRET = "htvg8xRvzrMmxzIqDSoeIDSqEhydh8aFzRSiHbRIHbh"
TEST_WORKER_ID = "worker-001"
TEST_USER_ID = "user-777"
TEST_PARCEL_ID = "parcel-999"

if platform == "android":
    from jnius import autoclass
    LockerHceService = autoclass("org.test.lockernfc.LockerHceService")
    PythonActivity = autoclass("org.kivy.android.PythonActivity")
    NfcAdapter = autoclass("android.nfc.NfcAdapter")
    CardEmulation = autoclass("android.nfc.cardemulation.CardEmulation")
    ComponentName = autoclass("android.content.ComponentName")
else:
    LockerHceService = None


def b64url_encode(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode("ascii")


def create_hs256_jwt(claims: dict, secret: str) -> str:
    header = {"alg": "HS256", "typ": "JWT"}
    header_b64 = b64url_encode(json.dumps(header, separators=(",", ":")).encode("utf-8"))
    payload_b64 = b64url_encode(json.dumps(claims, separators=(",", ":")).encode("utf-8"))
    signing_input = f"{header_b64}.{payload_b64}".encode("ascii")
    signature = hmac.new(secret.encode("utf-8"), signing_input, hashlib.sha256).digest()
    return f"{header_b64}.{payload_b64}.{b64url_encode(signature)}"


class LockerNfcApp(App):
    def build(self):
        self.role = "WORKER"
        self.selected_door = 0
        self.door_buttons = []

        root = BoxLayout(orientation="vertical", padding=24, spacing=16)

        # 1. Role Switcher Bar (WORKER / USER)
        role_bar = BoxLayout(orientation="horizontal", spacing=12, size_hint=(1, 0.14))
        self.btn_worker = Button(
            text="WORKER",
            font_size="20sp",
            bold=True,
            background_normal="",
        )
        self.btn_user = Button(
            text="USER",
            font_size="20sp",
            bold=True,
            background_normal="",
        )
        self.btn_worker.bind(on_press=lambda _: self.set_role("WORKER"))
        self.btn_user.bind(on_press=lambda _: self.set_role("USER"))
        role_bar.add_widget(self.btn_worker)
        role_bar.add_widget(self.btn_user)
        root.add_widget(role_bar)

        # 2. Status & Claims Preview
        self.status_label = Label(
            text="",
            font_size="16sp",
            halign="center",
            valign="middle",
            size_hint=(1, 0.26),
        )
        self.status_label.bind(size=self.status_label.setter("text_size"))
        root.add_widget(self.status_label)

        # 3. Dynamic Content Container (Door table for WORKER / Tap prompt for USER)
        self.content_area = BoxLayout(orientation="vertical", size_hint=(1, 0.60))

        self.door_grid = GridLayout(cols=3, spacing=12)
        for i in range(9):
            btn = Button(
                text=f"Door {i}",
                font_size="22sp",
                background_normal="",
            )
            btn.bind(on_press=lambda _, num=i: self.select_door(num))
            self.door_buttons.append(btn)
            self.door_grid.add_widget(btn)

        self.user_placeholder = Label(
            text=f"USER MODE READY\n\nuser_id: {TEST_USER_ID}\nparcel_id: {TEST_PARCEL_ID}\n\nTap phone to locker NFC reader",
            font_size="20sp",
            halign="center",
            valign="middle",
        )
        self.user_placeholder.bind(size=self.user_placeholder.setter("text_size"))

        root.add_widget(self.content_area)

        self.refresh_ui_and_token()
        self.set_preferred_hce(True)
        return root

    def set_role(self, role: str):
        self.role = role
        self.refresh_ui_and_token()

    def select_door(self, door_num: int):
        self.selected_door = door_num
        self.refresh_ui_and_token()

    def refresh_ui_and_token(self):
        active_color = (0.22, 0.74, 0.97, 1)
        inactive_color = (0.20, 0.25, 0.33, 1)

        # Highlight active role button
        self.btn_worker.background_color = active_color if self.role == "WORKER" else inactive_color
        self.btn_user.background_color = active_color if self.role == "USER" else inactive_color

        # Swap middle view based on role
        self.content_area.clear_widgets()
        if self.role == "WORKER":
            self.content_area.add_widget(self.door_grid)
            for idx, btn in enumerate(self.door_buttons):
                btn.background_color = active_color if idx == self.selected_door else inactive_color

            claims = {
                "user_role": "WORKER",
                "user_id": TEST_WORKER_ID,
                "parcel_id": TEST_PARCEL_ID,
                "door_index": self.selected_door,
            }
        else:
            self.content_area.add_widget(self.user_placeholder)
            claims = {
                "user_role": "USER",
                "user_id": TEST_USER_ID,
                "parcel_id": TEST_PARCEL_ID,
            }

        token = create_hs256_jwt(claims, JWT_SECRET)

        self.status_label.text = (
            f"Active Claims: {json.dumps(claims)}\n"
            f"JWT Length: {len(token)} bytes — Ready to tap!"
        )

        # Update Java HCE service payload
        if LockerHceService is not None:
            LockerHceService.selectedDoor = token

    def set_preferred_hce(self, enable: bool):
        if platform != "android":
            return
        try:
            activity = PythonActivity.mActivity
            adapter = NfcAdapter.getDefaultAdapter(activity)
            if adapter:
                ce = CardEmulation.getInstance(adapter)
                comp = ComponentName(activity, "org.test.lockernfc.LockerHceService")
                if enable:
                    ce.setPreferredService(activity, comp)
                else:
                    ce.unsetPreferredService(activity)
        except Exception as e:
            self.status_label.text = f"NFC Warning: {e}"

    def on_resume(self):
        self.set_preferred_hce(True)

    def on_pause(self):
        self.set_preferred_hce(False)
        return True


if __name__ == "__main__":
    LockerNfcApp().run()
