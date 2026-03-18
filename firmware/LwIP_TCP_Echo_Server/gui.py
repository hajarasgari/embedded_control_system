import tkinter as tk
from tkinter import scrolledtext, ttk
import socket
import threading

# -----------------------------
# Configuration
# -----------------------------
STM_IP = "192.168.0.20"
STM_PORT = 7
sock = None

# -----------------------------
# Functions
# -----------------------------
def connect_to_board():
    global sock
    try:
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.connect((STM_IP, STM_PORT))
        append_log(f"✅ Connected to {STM_IP}:{STM_PORT}")
        threading.Thread(target=receive_messages, daemon=True).start()
        connect_btn.config(state=tk.DISABLED)
    except Exception as e:
        append_log(f"❌ Connection error: {e}")

def send_message():
    """Send message according to selected mode"""
    message = entry.get()
    if not message or not sock:
        return

    try:
        if mode_var.get() == "message":
            # Send the message itself as raw bytes
            data_bytes = message.encode()
            display_text.insert(tk.END, f"Sent Message: {message}\n\n")
            append_log(f"➡ Sent message: '{message}'")
        else:
            # Send ASCII numeric format as string
            ascii_list = [ord(c) for c in message]
            ascii_str = ' '.join(str(a) for a in ascii_list)
            data_bytes = ascii_str.encode()
            display_text.insert(tk.END, f"Sent ASCII Codes: {ascii_str}\n\n")
            append_log(f"➡ Sent ASCII codes as string: '{ascii_str}' -> '{message}'")

        display_text.see(tk.END)
        sock.sendall(data_bytes)
        entry.delete(0, tk.END)
    except Exception as e:
        append_log(f"❌ Send error: {e}")

def receive_messages():
    global sock
    while True:
        try:
            data = sock.recv(1024)
            if data:
                ascii_received = list(data)
                chars_received = data.decode(errors='replace')
                root.after(0, append_log, f"⬅ Received: ASCII {ascii_received} -> '{chars_received}'")
        except:
            break

def append_log(message):
    """Thread-safe way to append text to Logs section"""
    log_text.insert(tk.END, message + "\n")
    log_text.see(tk.END)

# -----------------------------
# GUI - Single Window
# -----------------------------
root = tk.Tk()
root.title("STM32 TCP Client")
root.configure(bg="#f0f0f0")
root.geometry("700x700")

# --- Styles ---
style = ttk.Style()
style.configure("TButton", font=("Arial", 10, "bold"), padding=5)
style.map("TButton",
          foreground=[('active', 'white')],
          background=[('active', '#4CAF50')])
header_font = ("Arial", 11, "bold")

# --- Connect Button ---
connect_btn = ttk.Button(root, text="Connect to STM32", command=connect_to_board)
connect_btn.pack(pady=(10,5))

# --- Entry and Send Button ---
entry_frame = tk.Frame(root, bg="#f0f0f0")
entry_frame.pack(padx=10, pady=5, fill=tk.X)

entry = tk.Entry(entry_frame, width=50, font=("Arial", 10))
entry.pack(side=tk.LEFT, padx=(0,5), fill=tk.X, expand=True)

send_btn = ttk.Button(entry_frame, text="Send", command=send_message)
send_btn.pack(side=tk.LEFT)

# --- Mode selection ---
mode_var = tk.StringVar(value="message")
mode_frame = tk.Frame(root, bg="#f0f0f0")
mode_frame.pack(padx=10, pady=5, fill=tk.X)

tk.Label(mode_frame, text="Send mode:", font=("Arial", 10), bg="#f0f0f0").pack(side=tk.LEFT)
tk.Radiobutton(mode_frame, text="Message", variable=mode_var, value="message", bg="#f0f0f0").pack(side=tk.LEFT, padx=5)
tk.Radiobutton(mode_frame, text="ASCII Codes", variable=mode_var, value="ascii", bg="#f0f0f0").pack(side=tk.LEFT, padx=5)

# --- Sent Messages Section ---
sent_frame = tk.Frame(root, bg="#e6f7ff", bd=2, relief=tk.RIDGE)
sent_frame.pack(fill=tk.BOTH, padx=10, pady=(10,5), expand=True)
tk.Label(sent_frame, text="Sent Messages / ASCII Codes", font=header_font, bg="#e6f7ff").pack(pady=(5,0))
display_text = scrolledtext.ScrolledText(sent_frame, width=80, height=12, bg="#ffffff")
display_text.pack(padx=10, pady=5, fill=tk.BOTH, expand=True)

# --- Logs Section ---
log_frame = tk.Frame(root, bg="#fff0f5", bd=2, relief=tk.RIDGE)
log_frame.pack(fill=tk.BOTH, padx=10, pady=(5,10), expand=True)
tk.Label(log_frame, text="Logs / Received Messages", font=header_font, bg="#fff0f5").pack(pady=(5,0))
log_text = scrolledtext.ScrolledText(log_frame, width=80, height=12, bg="#ffffff")
log_text.pack(padx=10, pady=5, fill=tk.BOTH, expand=True)

root.mainloop()
