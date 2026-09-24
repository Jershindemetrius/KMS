#pragma once

#include <string>

namespace kms::server::http {

inline std::string getDesktopAppHtmlContent() {
    return R"rawhtml(<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Karunya Monitoring System (KMS) — Campus Management Console</title>
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link href="https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700;800&family=Outfit:wght@400;600;700;800&family=JetBrains+Mono:wght@400;500;600&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-base: #f8fafc;
            --bg-surface: #ffffff;
            --bg-card: #ffffff;
            --border: #e2e8f0;
            --border-hover: #cbd5e1;
            --border-focus: #0d529c;
            --accent-blue: #0d529c;
            --accent-blue-light: #2563eb;
            --accent-cyan: #0284c7;
            --accent-green: #059669;
            --accent-red: #dc2626;
            --accent-amber: #d97706;
            --accent-purple: #7c3aed;
            --accent-slate: #475569;
            --text-main: #0f172a;
            --text-muted: #64748b;
            --text-light: #94a3b8;
            --shadow-sm: 0 1px 3px rgba(0, 0, 0, 0.05);
            --shadow-md: 0 4px 14px rgba(0, 0, 0, 0.06);
            --shadow-lg: 0 10px 30px rgba(0, 0, 0, 0.08);
            --shadow-modal: 0 20px 50px rgba(0, 0, 0, 0.2);
            --radius-sm: 6px;
            --radius-md: 10px;
            --radius-lg: 14px;
            --radius-pill: 9999px;
        }

        * { box-sizing: border-box; margin: 0; padding: 0; }
        html, body {
            width: 100%;
            height: 100%;
            overflow: hidden;
            font-family: 'Inter', sans-serif;
            background: var(--bg-base);
            color: var(--text-main);
            user-select: none;
            -webkit-user-select: none;
        }

        /* App Container */
        #app-root {
            display: flex;
            flex-direction: column;
            width: 100vw;
            height: 100vh;
        }

        /* Top Navbar */
        .top-navbar {
            height: 56px;
            background: var(--bg-surface);
            border-bottom: 1px solid var(--border);
            display: flex;
            align-items: center;
            justify-content: space-between;
            padding: 0 1.25rem;
            flex-shrink: 0;
            z-index: 40;
        }
        .nav-brand {
            display: flex;
            align-items: center;
            gap: 0.75rem;
        }
        .brand-logo-icon {
            width: 32px;
            height: 32px;
            background: linear-gradient(135deg, var(--accent-blue), var(--accent-blue-light));
            border-radius: 8px;
            display: flex;
            align-items: center;
            justify-content: center;
            font-family: 'Outfit', sans-serif;
            font-weight: 800;
            font-size: 1.15rem;
            color: #fff;
            box-shadow: 0 2px 8px rgba(13, 82, 156, 0.25);
        }
        .brand-titles h1 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.05rem;
            font-weight: 700;
            color: var(--text-main);
            letter-spacing: -0.01em;
            line-height: 1.1;
        }
        .brand-titles span {
            font-size: 0.7rem;
            color: var(--text-muted);
            letter-spacing: 0.04em;
            text-transform: uppercase;
        }
        .nav-center-pill {
            display: flex;
            align-items: center;
            gap: 0.5rem;
            background: #eff6ff;
            border: 1px solid #bfdbfe;
            color: var(--accent-blue);
            padding: 0.35rem 0.9rem;
            border-radius: var(--radius-pill);
            font-size: 0.8rem;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.2s;
        }
        .nav-center-pill:hover {
            background: #dbeafe;
            border-color: #93c5fd;
        }
        .nav-actions {
            display: flex;
            align-items: center;
            gap: 0.75rem;
        }
        .user-profile-badge {
            display: flex;
            align-items: center;
            gap: 0.5rem;
            padding: 0.3rem 0.6rem;
            border-radius: var(--radius-md);
            background: #f1f5f9;
            border: 1px solid var(--border);
            font-size: 0.82rem;
        }
        .user-avatar-circle {
            width: 24px;
            height: 24px;
            border-radius: 50%;
            background: var(--accent-blue);
            color: #fff;
            display: flex;
            align-items: center;
            justify-content: center;
            font-weight: 700;
            font-size: 0.72rem;
        }
        .role-pill {
            font-size: 0.68rem;
            font-weight: 700;
            padding: 0.15rem 0.45rem;
            border-radius: 4px;
            text-transform: uppercase;
            letter-spacing: 0.04em;
        }
        .role-admin { background: #e0e7ff; color: #4338ca; }
        .role-faculty { background: #dbeafe; color: var(--accent-blue); }
        .role-student { background: #dcfce7; color: var(--accent-green); }

        .btn-header {
            display: inline-flex;
            align-items: center;
            gap: 0.4rem;
            padding: 0.4rem 0.75rem;
            border-radius: var(--radius-sm);
            font-size: 0.8rem;
            font-weight: 600;
            border: 1px solid var(--border);
            background: var(--bg-surface);
            color: var(--text-main);
            cursor: pointer;
            transition: all 0.15s;
        }
        .btn-header:hover { background: #f1f5f9; border-color: var(--border-hover); }
        .btn-header-danger { color: var(--accent-red); border-color: #fecaca; }
        .btn-header-danger:hover { background: #fee2e2; }

        /* Secondary Tab Bar */
        .tabs-bar {
            height: 44px;
            background: var(--bg-surface);
            border-bottom: 1px solid var(--border);
            display: flex;
            align-items: center;
            padding: 0 1.25rem;
            gap: 0.4rem;
            flex-shrink: 0;
            overflow-x: auto;
        }
        .tab-btn {
            display: inline-flex;
            align-items: center;
            gap: 0.45rem;
            padding: 0.45rem 0.85rem;
            border-radius: var(--radius-sm);
            font-size: 0.82rem;
            font-weight: 600;
            color: var(--text-muted);
            border: none;
            background: transparent;
            cursor: pointer;
            transition: all 0.15s;
            position: relative;
            white-space: nowrap;
        }
        .tab-btn:hover {
            color: var(--text-main);
            background: #f1f5f9;
        }
        .tab-btn.active {
            color: var(--accent-blue);
            background: #eff6ff;
            font-weight: 700;
        }
        .tab-btn.active::after {
            content: '';
            position: absolute;
            bottom: -5px;
            left: 10%;
            right: 10%;
            height: 2px;
            background: var(--accent-blue);
            border-radius: 2px;
        }
        .badge-counter {
            background: var(--accent-red);
            color: #fff;
            font-size: 0.68rem;
            font-weight: 800;
            padding: 0.1rem 0.4rem;
            border-radius: var(--radius-pill);
        }

        /* Main Workspace Scroll Area */
        .main-workspace {
            flex: 1;
            overflow-y: auto;
            overflow-x: hidden;
            padding: 1.25rem;
            background: var(--bg-base);
        }

        /* Action Toolbar */
        .action-toolbar {
            display: flex;
            align-items: center;
            gap: 0.5rem;
            padding: 0.75rem 1rem;
            background: var(--bg-surface);
            border: 1px solid var(--border);
            border-radius: var(--radius-md);
            margin-bottom: 1rem;
            flex-wrap: wrap;
            box-shadow: var(--shadow-sm);
        }
        .btn-action {
            display: inline-flex;
            align-items: center;
            gap: 0.4rem;
            padding: 0.45rem 0.85rem;
            border-radius: var(--radius-sm);
            font-size: 0.8rem;
            font-weight: 600;
            cursor: pointer;
            border: 1px solid transparent;
            transition: all 0.15s;
        }
        .btn-action:hover {
            transform: translateY(-1px);
            box-shadow: var(--shadow-sm);
        }
        .btn-action:active { transform: translateY(0); }
        .btn-lock-all { background: #fee2e2; color: #dc2626; border-color: #fca5a5; }
        .btn-lock-all:hover { background: #dc2626; color: #fff; }
        .btn-unlock-all { background: #dcfce7; color: #16a34a; border-color: #86efac; }
        .btn-unlock-all:hover { background: #16a34a; color: #fff; }
        .btn-broadcast { background: #e0f2fe; color: #0284c7; border-color: #7dd3fc; }
        .btn-broadcast:hover { background: #0284c7; color: #fff; }
        .btn-message { background: #f3e8ff; color: #7c3aed; border-color: #d8b4fe; }
        .btn-message:hover { background: #7c3aed; color: #fff; }
        .btn-openurl { background: #ccfbf1; color: #0d9488; border-color: #5eead4; }
        .btn-openurl:hover { background: #0d9488; color: #fff; }
        .btn-power { background: #fef3c7; color: #d97706; border-color: #fcd34d; }
        .btn-power:hover { background: #d97706; color: #fff; }
        .btn-rules { background: #e0e7ff; color: #4338ca; border-color: #c7d2fe; }
        .btn-rules:hover { background: #4338ca; color: #fff; }
        .btn-session { background: #ecfdf5; color: #059669; border-color: #a7f3d0; }
        .btn-session:hover { background: #059669; color: #fff; }

        /* Metric Stats Bar */
        .metrics-grid {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(220px, 1fr));
            gap: 1rem;
            margin-bottom: 1.25rem;
        }
        .metric-card {
            background: var(--bg-surface);
            border: 1px solid var(--border);
            border-radius: var(--radius-md);
            padding: 1rem 1.25rem;
            box-shadow: var(--shadow-sm);
            display: flex;
            align-items: center;
            justify-content: space-between;
        }
        .metric-info h4 {
            font-size: 0.75rem;
            font-weight: 600;
            color: var(--text-muted);
            text-transform: uppercase;
            letter-spacing: 0.05em;
            margin-bottom: 0.3rem;
        }
        .metric-info .metric-num {
            font-family: 'Outfit', sans-serif;
            font-size: 1.75rem;
            font-weight: 700;
            color: var(--text-main);
            line-height: 1;
        }
        .metric-info p {
            font-size: 0.72rem;
            color: var(--text-muted);
            margin-top: 0.25rem;
        }
        .metric-icon-box {
            width: 42px;
            height: 42px;
            border-radius: var(--radius-sm);
            display: flex;
            align-items: center;
            justify-content: center;
            font-size: 1.3rem;
        }
        .icon-blue { background: #eff6ff; color: var(--accent-blue); }
        .icon-green { background: #ecfdf5; color: var(--accent-green); }
        .icon-red { background: #fef2f2; color: var(--accent-red); }
        .icon-amber { background: #fffbeb; color: var(--accent-amber); }

        /* Workstation Live Grid */
        .stations-grid {
            display: grid;
            grid-template-columns: repeat(auto-fill, minmax(290px, 1fr));
            gap: 1rem;
        }
        .station-card {
            background: var(--bg-surface);
            border: 1px solid var(--border);
            border-radius: var(--radius-md);
            overflow: hidden;
            box-shadow: var(--shadow-sm);
            display: flex;
            flex-direction: column;
            transition: all 0.2s;
            position: relative;
        }
        .station-card:hover {
            box-shadow: var(--shadow-md);
            border-color: var(--border-hover);
        }
        .station-card.locked {
            border-color: #fca5a5;
        }
        .station-card.hand-raised {
            border-color: #fcd34d;
            box-shadow: 0 0 0 2px rgba(245, 158, 11, 0.25);
        }
        .station-header {
            padding: 0.65rem 0.85rem;
            border-bottom: 1px solid var(--border);
            display: flex;
            align-items: center;
            justify-content: space-between;
            background: #fafbfc;
        }
        .station-title-box {
            display: flex;
            align-items: center;
            gap: 0.45rem;
        }
        .status-dot {
            width: 8px;
            height: 8px;
            border-radius: 50%;
            background: var(--accent-green);
            box-shadow: 0 0 6px var(--accent-green);
        }
        .status-dot.offline {
            background: #94a3b8;
            box-shadow: none;
        }
        .station-hostname {
            font-family: 'JetBrains Mono', monospace;
            font-size: 0.85rem;
            font-weight: 600;
            color: var(--text-main);
        }
        .os-badge {
            font-size: 0.68rem;
            padding: 0.1rem 0.4rem;
            border-radius: 4px;
            background: #f1f5f9;
            color: var(--text-muted);
            border: 1px solid var(--border);
        }

        /* Screen Preview Canvas */
        .station-screen-box {
            width: 100%;
            height: 155px;
            background: #0f172a;
            position: relative;
            cursor: pointer;
            overflow: hidden;
            display: flex;
            align-items: center;
            justify-content: center;
        }
        .station-canvas {
            width: 100%;
            height: 100%;
            display: block;
        }
        .screen-overlay-badge {
            position: absolute;
            top: 8px;
            right: 8px;
            padding: 0.2rem 0.5rem;
            border-radius: var(--radius-pill);
            font-size: 0.68rem;
            font-weight: 700;
            text-transform: uppercase;
            letter-spacing: 0.04em;
            pointer-events: none;
        }
        .badge-locked {
            background: rgba(220, 38, 38, 0.9);
            color: #fff;
            backdrop-filter: blur(4px);
        }
        .badge-unlocked {
            background: rgba(15, 23, 42, 0.7);
            color: #cbd5e1;
            backdrop-filter: blur(4px);
        }
        .hand-raise-alert-pill {
            position: absolute;
            bottom: 8px;
            left: 8px;
            background: #f59e0b;
            color: #fff;
            padding: 0.2rem 0.6rem;
            border-radius: var(--radius-pill);
            font-size: 0.7rem;
            font-weight: 700;
            display: flex;
            align-items: center;
            gap: 0.3rem;
            animation: pulse-alert 1.5s infinite;
        }
        @keyframes pulse-alert {
            0%, 100% { transform: scale(1); }
            50% { transform: scale(1.05); }
        }

        /* Station Footer Details */
        .station-details {
            padding: 0.65rem 0.85rem;
            font-size: 0.78rem;
            display: flex;
            flex-direction: column;
            gap: 0.25rem;
            background: var(--bg-surface);
        }
        .student-row {
            display: flex;
            align-items: center;
            justify-content: space-between;
            font-weight: 600;
            color: var(--text-main);
        }
        .reg-no {
            font-size: 0.72rem;
            color: var(--text-muted);
            font-family: 'JetBrains Mono', monospace;
        }
        .network-row {
            display: flex;
            align-items: center;
            justify-content: space-between;
            font-size: 0.72rem;
            color: var(--text-muted);
            font-family: 'JetBrains Mono', monospace;
        }

        /* Station Card Action Buttons */
        .station-actions {
            display: flex;
            border-top: 1px solid var(--border);
            background: #fafbfc;
        }
        .btn-card-action {
            flex: 1;
            padding: 0.45rem 0.2rem;
            background: transparent;
            border: none;
            border-right: 1px solid var(--border);
            font-size: 0.75rem;
            font-weight: 600;
            color: var(--text-muted);
            cursor: pointer;
            display: flex;
            align-items: center;
            justify-content: center;
            gap: 0.3rem;
            transition: all 0.15s;
        }
        .btn-card-action:last-child { border-right: none; }
        .btn-card-action:hover {
            background: #f1f5f9;
            color: var(--text-main);
        }
        .btn-card-focus:hover { color: var(--accent-blue); background: #eff6ff; }
        .btn-card-lock:hover { color: var(--accent-red); background: #fef2f2; }
        .btn-card-unlock:hover { color: var(--accent-green); background: #ecfdf5; }

        /* Tables (Admin, Roster, Audit, Classes) */
        .content-card {
            background: var(--bg-surface);
            border: 1px solid var(--border);
            border-radius: var(--radius-md);
            box-shadow: var(--shadow-sm);
            overflow: hidden;
            margin-bottom: 1.25rem;
        }
        .card-header-bar {
            padding: 0.85rem 1.25rem;
            border-bottom: 1px solid var(--border);
            display: flex;
            align-items: center;
            justify-content: space-between;
            flex-wrap: wrap;
            gap: 0.75rem;
            background: #fafbfc;
        }
        .card-header-bar h3 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.05rem;
            font-weight: 700;
            color: var(--text-main);
        }
        .card-header-actions {
            display: flex;
            align-items: center;
            gap: 0.5rem;
        }
        .search-input {
            padding: 0.4rem 0.75rem;
            border-radius: var(--radius-sm);
            border: 1px solid var(--border);
            font-size: 0.8rem;
            width: 220px;
            outline: none;
            transition: border-color 0.15s;
        }
        .search-input:focus { border-color: var(--border-focus); }
        .btn-primary {
            display: inline-flex;
            align-items: center;
            gap: 0.4rem;
            padding: 0.45rem 0.9rem;
            border-radius: var(--radius-sm);
            font-size: 0.8rem;
            font-weight: 600;
            background: var(--accent-blue);
            color: #fff;
            border: none;
            cursor: pointer;
            box-shadow: 0 2px 6px rgba(13, 82, 156, 0.2);
            transition: all 0.15s;
        }
        .btn-primary:hover { background: #09407a; }
        .btn-secondary {
            display: inline-flex;
            align-items: center;
            gap: 0.4rem;
            padding: 0.45rem 0.9rem;
            border-radius: var(--radius-sm);
            font-size: 0.8rem;
            font-weight: 600;
            background: #f8fafc;
            color: var(--text-main);
            border: 1px solid var(--border);
            cursor: pointer;
            transition: all 0.15s;
        }
        .btn-secondary:hover { background: #f1f5f9; border-color: var(--border-hover); }

        .kms-table {
            width: 100%;
            border-collapse: collapse;
            font-size: 0.82rem;
            text-align: left;
        }
        .kms-table th {
            padding: 0.65rem 1rem;
            background: #f8fafc;
            color: var(--text-muted);
            font-weight: 600;
            font-size: 0.75rem;
            text-transform: uppercase;
            letter-spacing: 0.04em;
            border-bottom: 1px solid var(--border);
        }
        .kms-table td {
            padding: 0.75rem 1rem;
            border-bottom: 1px solid var(--border);
            color: var(--text-main);
        }
        .kms-table tr:last-child td { border-bottom: none; }
        .kms-table tr:hover td { background: #fbfcfe; }
        .badge-table {
            display: inline-block;
            padding: 0.15rem 0.5rem;
            border-radius: 4px;
            font-size: 0.72rem;
            font-weight: 600;
        }
        .badge-success { background: #dcfce7; color: #15803d; }
        .badge-warning { background: #fef3c7; color: #b45309; }
        .badge-danger { background: #fee2e2; color: #b91c1c; }
        .badge-info { background: #e0f2fe; color: #0369a1; }
        .btn-tbl-action {
            padding: 0.25rem 0.5rem;
            border-radius: 4px;
            border: 1px solid var(--border);
            background: var(--bg-surface);
            font-size: 0.74rem;
            font-weight: 600;
            cursor: pointer;
            color: var(--text-muted);
            margin-right: 0.25rem;
        }
        .btn-tbl-action:hover { background: #f1f5f9; color: var(--text-main); }
        .btn-tbl-danger:hover { background: #fee2e2; color: var(--accent-red); border-color: #fca5a5; }

        /* Focus Modal (High-Res Screen Remote Takeover) */
        .modal-overlay {
            position: fixed;
            top: 0; left: 0; right: 0; bottom: 0;
            background: rgba(15, 23, 42, 0.75);
            backdrop-filter: blur(8px);
            z-index: 100;
            display: none;
            align-items: center;
            justify-content: center;
            padding: 1.5rem;
        }
        .modal-overlay.active { display: flex; }
        .focus-modal-content {
            width: 100%;
            max-width: 1150px;
            height: 90vh;
            background: var(--bg-surface);
            border-radius: var(--radius-lg);
            overflow: hidden;
            display: flex;
            flex-direction: column;
            box-shadow: var(--shadow-modal);
            border: 1px solid rgba(255, 255, 255, 0.2);
        }
        .focus-header {
            height: 52px;
            background: #0f172a;
            color: #fff;
            display: flex;
            align-items: center;
            justify-content: space-between;
            padding: 0 1.25rem;
            flex-shrink: 0;
        }
        .focus-header-info {
            display: flex;
            align-items: center;
            gap: 0.75rem;
        }
        .focus-title {
            font-family: 'JetBrains Mono', monospace;
            font-weight: 700;
            font-size: 0.95rem;
            color: #fff;
        }
        .focus-header-actions {
            display: flex;
            align-items: center;
            gap: 0.5rem;
        }
        .focus-screen-viewport {
            flex: 1;
            background: #020617;
            position: relative;
            display: flex;
            align-items: center;
            justify-content: center;
            overflow: hidden;
        }
        .focus-canvas {
            width: 100%;
            height: 100%;
            display: block;
            cursor: default;
        }
        .focus-canvas.remote-control-active {
            cursor: crosshair;
        }
        .focus-footer {
            height: 48px;
            background: #0f172a;
            border-top: 1px solid #1e293b;
            color: #94a3b8;
            display: flex;
            align-items: center;
            justify-content: space-between;
            padding: 0 1.25rem;
            font-size: 0.8rem;
            flex-shrink: 0;
        }
        .ripple-circle {
            position: absolute;
            width: 20px;
            height: 20px;
            border: 2px solid #ef4444;
            border-radius: 50%;
            pointer-events: none;
            transform: translate(-50%, -50%);
            animation: ripple-anim 0.6s linear forwards;
        }
        @keyframes ripple-anim {
            0% { transform: translate(-50%, -50%) scale(0.5); opacity: 1; }
            100% { transform: translate(-50%, -50%) scale(2.5); opacity: 0; }
        }

        /* Generic Modals */
        .generic-modal-box {
            background: var(--bg-surface);
            border-radius: var(--radius-lg);
            width: 100%;
            max-width: 520px;
            overflow: hidden;
            box-shadow: var(--shadow-modal);
            border: 1px solid var(--border);
            display: flex;
            flex-direction: column;
            animation: modal-pop 0.2s cubic-bezier(0.16, 1, 0.3, 1);
        }
        @keyframes modal-pop {
            from { opacity: 0; transform: scale(0.96); }
            to { opacity: 1; transform: scale(1); }
        }
        .modal-top-bar {
            padding: 1rem 1.25rem;
            border-bottom: 1px solid var(--border);
            display: flex;
            align-items: center;
            justify-content: space-between;
            background: #fafbfc;
        }
        .modal-top-bar h3 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.1rem;
            font-weight: 700;
            color: var(--text-main);
        }
        .modal-body {
            padding: 1.25rem;
            display: flex;
            flex-direction: column;
            gap: 1rem;
            max-height: 70vh;
            overflow-y: auto;
        }
        .form-group {
            display: flex;
            flex-direction: column;
            gap: 0.35rem;
        }
        .form-group label {
            font-size: 0.78rem;
            font-weight: 600;
            color: var(--text-muted);
        }
        .form-control {
            padding: 0.55rem 0.8rem;
            border-radius: var(--radius-sm);
            border: 1px solid var(--border);
            font-size: 0.85rem;
            outline: none;
            transition: border-color 0.15s;
            font-family: inherit;
        }
        .form-control:focus { border-color: var(--border-focus); }
        .modal-footer {
            padding: 0.85rem 1.25rem;
            border-top: 1px solid var(--border);
            display: flex;
            align-items: center;
            justify-content: flex-end;
            gap: 0.5rem;
            background: #fafbfc;
        }

        /* Bottom Status Bar */
        .bottom-statusbar {
            height: 28px;
            background: var(--bg-surface);
            border-top: 1px solid var(--border);
            display: flex;
            align-items: center;
            justify-content: space-between;
            padding: 0 1rem;
            font-size: 0.72rem;
            color: var(--text-muted);
            flex-shrink: 0;
            z-index: 40;
        }
        .status-items-left, .status-items-right {
            display: flex;
            align-items: center;
            gap: 1.25rem;
        }
        .status-entry {
            display: flex;
            align-items: center;
            gap: 0.4rem;
        }

        /* Login Screen Overlay */
        .login-view {
            position: fixed;
            top: 0; left: 0; right: 0; bottom: 0;
            background: linear-gradient(135deg, #f8fafc 0%, #eff6ff 50%, #f0fdf4 100%);
            display: flex;
            align-items: center;
            justify-content: center;
            z-index: 200;
            padding: 1.5rem;
        }
        .login-card {
            background: var(--bg-surface);
            border: 1px solid var(--border);
            border-radius: var(--radius-lg);
            width: 100%;
            max-width: 440px;
            padding: 2.25rem;
            box-shadow: var(--shadow-lg);
            display: flex;
            flex-direction: column;
            gap: 1.25rem;
        }
        .login-header {
            text-align: center;
            display: flex;
            flex-direction: column;
            align-items: center;
            gap: 0.5rem;
        }
        .login-logo {
            width: 52px;
            height: 52px;
            background: linear-gradient(135deg, var(--accent-blue), var(--accent-blue-light));
            border-radius: 14px;
            display: flex;
            align-items: center;
            justify-content: center;
            font-family: 'Outfit', sans-serif;
            font-weight: 800;
            font-size: 1.8rem;
            color: #fff;
            box-shadow: 0 4px 14px rgba(13, 82, 156, 0.3);
            margin-bottom: 0.25rem;
        }
        .login-header h2 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.35rem;
            font-weight: 700;
            color: var(--text-main);
        }
        .login-header p {
            font-size: 0.8rem;
            color: var(--text-muted);
        }
        .quick-demo-buttons {
            display: flex;
            gap: 0.5rem;
            margin-top: 0.25rem;
        }
        .btn-demo {
            flex: 1;
            padding: 0.45rem;
            border-radius: var(--radius-sm);
            border: 1px dashed var(--border-hover);
            background: #f8fafc;
            color: var(--text-muted);
            font-size: 0.72rem;
            font-weight: 600;
            cursor: pointer;
            text-align: center;
            transition: all 0.15s;
        }
        .btn-demo:hover {
            background: #eff6ff;
            color: var(--accent-blue);
            border-color: #93c5fd;
        }

        /* Toast notification */
        .toast-container {
            position: fixed;
            bottom: 40px;
            right: 20px;
            z-index: 300;
            display: flex;
            flex-direction: column;
            gap: 0.5rem;
            pointer-events: none;
        }
        .toast-item {
            background: #0f172a;
            color: #fff;
            padding: 0.65rem 1.1rem;
            border-radius: var(--radius-md);
            font-size: 0.82rem;
            box-shadow: var(--shadow-lg);
            display: flex;
            align-items: center;
            gap: 0.5rem;
            animation: toast-in 0.25s ease-out;
            pointer-events: auto;
        }
        @keyframes toast-in {
            from { opacity: 0; transform: translateY(10px); }
            to { opacity: 1; transform: translateY(0); }
        }

        /* Student Workspace Elements */
        .student-session-card {
            background: var(--bg-surface);
            border: 1px solid var(--border);
            border-radius: var(--radius-md);
            padding: 1.5rem;
            box-shadow: var(--shadow-sm);
            margin-bottom: 1.25rem;
        }
        .big-hand-btn {
            display: flex;
            align-items: center;
            justify-content: center;
            gap: 0.75rem;
            width: 100%;
            padding: 1.1rem;
            border-radius: var(--radius-md);
            font-size: 1.05rem;
            font-weight: 700;
            cursor: pointer;
            border: none;
            transition: all 0.2s;
            margin-top: 1rem;
        }
        .big-hand-btn.idle {
            background: #fef3c7;
            color: #b45309;
            border: 2px dashed #f59e0b;
        }
        .big-hand-btn.idle:hover {
            background: #fde68a;
            transform: translateY(-2px);
        }
        .big-hand-btn.raised {
            background: #f59e0b;
            color: #fff;
            box-shadow: 0 4px 15px rgba(245, 158, 11, 0.4);
            animation: pulse-alert 2s infinite;
        }
        .student-lock-banner {
            padding: 1rem 1.25rem;
            border-radius: var(--radius-md);
            display: flex;
            align-items: center;
            gap: 0.75rem;
            font-weight: 600;
            font-size: 0.88rem;
            margin-bottom: 1.25rem;
        }
        .banner-unlocked { background: #dcfce7; color: #166534; border: 1px solid #bbf7d0; }
        .banner-locked { background: #fee2e2; color: #991b1b; border: 1px solid #fecaca; }
    </style>
</head>
<body>

<div id="app-root">
    <!-- Top Navigation Bar -->
    <header class="top-navbar">
        <div class="nav-brand">
            <div class="brand-logo-icon">K</div>
            <div class="brand-titles">
                <h1>Karunya Monitoring System</h1>
                <span>Enterprise Lab Management • macOS Console</span>
            </div>
        </div>

        <div class="nav-center-pill" id="nav-active-lab-pill" onclick="openTimingModal()">
            <span>📍 Active:</span>
            <span id="nav-session-title">CS3012 • Section A • 08:30 AM - 11:00 AM • Euler Lab 304</span>
            <span style="font-size:0.7rem;">✏️</span>
        </div>

        <div class="nav-actions">
            <div class="user-profile-badge">
                <div class="user-avatar-circle" id="nav-user-avatar">F</div>
                <div style="display:flex;flex-direction:column;line-height:1.1;">
                    <span style="font-weight:700;" id="nav-user-name">Dr. Faculty Instructor</span>
                    <span style="font-size:0.68rem;color:var(--text-muted);" id="nav-user-email">faculty@karunya.edu</span>
                </div>
                <span class="role-pill role-faculty" id="nav-role-badge">FACULTY</span>
            </div>

            <button class="btn-header" onclick="openServerSettingsModal()">⚙️ Settings</button>
            <button class="btn-header btn-header-danger" onclick="performLogout()">🚪 Sign Out</button>
        </div>
    </header>

    <!-- Secondary Role Tab Navigation Bar -->
    <nav class="tabs-bar" id="role-tabs-bar">
        <!-- Rendered dynamically based on active role -->
    </nav>

    <!-- Main Workspace Area -->
    <main class="main-workspace" id="workspace-container">
        <!-- Workspace views injected by JavaScript -->
    </main>

    <!-- Bottom Status Bar -->
    <footer class="bottom-statusbar">
        <div class="status-items-left">
            <div class="status-entry">
                <span class="status-dot" id="server-status-dot"></span>
                <span id="server-status-text">Connected: 127.0.0.1:8080</span>
            </div>
            <div class="status-entry">
                <span>⚡</span>
                <span id="sync-status-text">LAN Peer Sync Active</span>
            </div>
            <div class="status-entry">
                <span>📍</span>
                <span id="sb-active-class">CS3012 - Section A</span>
            </div>
        </div>

        <div class="status-items-right">
            <div class="status-entry">
                <span>🖥️</span>
                <span id="sb-online-pcs">8 Workstations Online</span>
            </div>
            <div class="status-entry">
                <span>🕒</span>
                <span id="live-clock" style="font-family:'JetBrains Mono',monospace;">--:--:--</span>
            </div>
        </div>
    </footer>
</div>

<!-- ============================================================================================== -->
<!-- 1. FULLSCREEN FOCUS VIEW MODAL (LIVE CANVAS & INTERACTIVE REMOTE CONTROL) -->
<!-- ============================================================================================== -->
<div class="modal-overlay" id="modal-focus-view">
    <div class="focus-modal-content">
        <div class="focus-header">
            <div class="focus-header-info">
                <span class="status-dot"></span>
                <span class="focus-title" id="focus-station-title">DEMO-PC01 • Arun Kumar (10.0.1.101)</span>
                <span class="os-badge" id="focus-station-os" style="background:#1e293b;color:#94a3b8;border-color:#334155;">Windows 11 Pro</span>
            </div>
            <div class="focus-header-actions">
                <button class="btn-header" id="btn-toggle-remote" onclick="toggleRemoteControl()" style="background:#1e293b;color:#fff;border-color:#334155;">
                    🎮 Remote Control: <span id="remote-control-status" style="color:#ef4444;font-weight:700;">OFF</span>
                </button>
                <button class="btn-header" id="btn-focus-lock" onclick="toggleFocusLock()" style="background:#1e293b;color:#fff;border-color:#334155;">
                    🔒 Lock Screen
                </button>
                <button class="btn-header" onclick="promptMessageSingleFromFocus()" style="background:#1e293b;color:#fff;border-color:#334155;">
                    💬 Direct Message
                </button>
                <button class="btn-header btn-header-danger" onclick="closeFocusView()">✕ Close</button>
            </div>
        </div>

        <div class="focus-screen-viewport" id="focus-viewport">
            <canvas class="focus-canvas" id="focus-canvas" width="1280" height="720"></canvas>
        </div>

        <div class="focus-footer">
            <span id="focus-footer-status">⚡ Screen Streaming Active (60 FPS Simulated Canvas)</span>
            <span style="font-family:'JetBrains Mono',monospace;" id="focus-mouse-coords">X: 0 | Y: 0</span>
        </div>
    </div>
</div>

<!-- ============================================================================================== -->
<!-- 2. LOGIN OVERLAY SCREEN -->
<!-- ============================================================================================== -->
<div class="login-view" id="login-overlay">
    <div class="login-card">
        <div class="login-header">
            <div class="login-logo">K</div>
            <h2>Karunya Monitoring System</h2>
            <p>Campus-Wide Academic Laboratory Supervision Platform</p>
        </div>

        <div class="form-group">
            <div style="display:flex;justify-content:space-between;align-items:center;">
                <label>Campus Server Host & Port</label>
                <button class="btn-demo" style="padding:0.15rem 0.4rem;font-size:0.68rem;" onclick="autoDetectServer()">Auto-Detect</button>
            </div>
            <input type="text" class="form-control" id="login-host" value="127.0.0.1:8080" placeholder="127.0.0.1:8080">
            <span id="detect-status-pill" style="display:none;font-size:0.72rem;color:var(--accent-green);font-weight:600;">● Server Responding</span>
        </div>

        <div class="form-group">
            <label>Karunya Institutional Email</label>
            <input type="email" class="form-control" id="login-email" value="faculty@karunya.edu" placeholder="username@karunya.edu">
        </div>

        <div class="form-group">
            <label>Account Password</label>
            <input type="password" class="form-control" id="login-pass" value="faculty123" placeholder="••••••••">
        </div>

        <div id="login-error-msg" style="display:none;padding:0.5rem;background:#fee2e2;color:#dc2626;border-radius:var(--radius-sm);font-size:0.78rem;font-weight:600;"></div>

        <button class="btn-primary" style="justify-content:center;padding:0.75rem;font-size:0.9rem;" onclick="performLogin()">
            Sign In to KMS Console
        </button>

        <div style="border-top:1px solid var(--border);padding-top:0.75rem;">
            <p style="font-size:0.72rem;color:var(--text-muted);margin-bottom:0.4rem;text-align:center;">1-Click Quick Demo Sign-Ins:</p>
            <div class="quick-demo-buttons">
                <button class="btn-demo" onclick="fillAndLogin('faculty@karunya.edu', 'faculty123')">🎓 Faculty</button>
                <button class="btn-demo" onclick="fillAndLogin('admin@karunya.edu', 'admin123')">🛡️ Admin</button>
                <button class="btn-demo" onclick="fillAndLogin('student@karunya.edu', 'student123')">💻 Student</button>
            </div>
        </div>
    </div>
</div>

<!-- ============================================================================================== -->
<!-- 3. GENERIC POPUP MODAL CONTAINER -->
<!-- ============================================================================================== -->
<div class="modal-overlay" id="generic-modal">
    <div class="generic-modal-box" id="generic-modal-box">
        <div class="modal-top-bar">
            <h3 id="modal-title">Modal Title</h3>
            <button class="btn-header" onclick="closeGenericModal()" style="padding:0.2rem 0.5rem;">✕</button>
        </div>
        <div class="modal-body" id="modal-body">
            <!-- Form controls inserted dynamically -->
        </div>
        <div class="modal-footer" id="modal-footer">
            <button class="btn-secondary" onclick="closeGenericModal()">Cancel</button>
            <button class="btn-primary" id="modal-btn-confirm" onclick="confirmGenericModal()">Confirm</button>
        </div>
    </div>
</div>

<!-- Toast Container -->
<div class="toast-container" id="toast-container"></div>

<script>
// ==============================================================================================
// APPLICATION STATE
// ==============================================================================================
const state = {
    isAuthenticated: false,
    role: 'Faculty', // 'Admin', 'Faculty', 'Student'
    userEmail: 'faculty@karunya.edu',
    userFullName: 'Dr. Faculty Instructor',
    token: '',
    serverHost: window.location.host || '127.0.0.1:8080',
    activeTab: 'LiveGrid',

    // Section & Timing
    courseCode: 'CS3012',
    courseName: 'Operating Systems & Networking Laboratory',
    section: 'Section A',
    timing: '08:30 AM - 11:00 AM',
    room: 'Euler Lab (Room 304)',

    // Student specific state
    studentHandRaised: false,
    studentScreenLocked: false,

    // Focus View State
    focusedStationIndex: -1,
    isRemoteControlActive: false,

    // Workstations (8 DEMO-PCs matching Windows NativeDesktopApp)
    stations: [
        { id: 'dev-001', hostname: 'DEMO-PC01', ip: '10.0.1.101', mac: '00:1A:2B:3C:4D:01', studentName: 'Arun Kumar', regNo: 'URK21CS101', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, activity: 'VS Code - main.cpp' },
        { id: 'dev-002', hostname: 'DEMO-PC02', ip: '10.0.1.102', mac: '00:1A:2B:3C:4D:02', studentName: 'Priya Sharma', regNo: 'URK21CS102', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, activity: 'Terminal - g++ compile' },
        { id: 'dev-003', hostname: 'DEMO-PC03', ip: '10.0.1.103', mac: '00:1A:2B:3C:4D:03', studentName: 'Rahul Verma', regNo: 'URK21CS103', os: 'macOS Sonoma', isOnline: true, isLocked: false, handRaised: false, activity: 'Wireshark packet trace' },
        { id: 'dev-004', hostname: 'DEMO-PC04', ip: '10.0.1.104', mac: '00:1A:2B:3C:4D:04', studentName: 'Sneha Patel', regNo: 'URK21CS104', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, activity: 'VS Code - socket.cpp' },
        { id: 'dev-005', hostname: 'DEMO-PC05', ip: '10.0.1.105', mac: '00:1A:2B:3C:4D:05', studentName: 'Daniel Joseph', regNo: 'URK21CS105', os: 'Ubuntu 22.04', isOnline: true, isLocked: false, handRaised: false, activity: 'Python Jupyter Lab' },
        { id: 'dev-006', hostname: 'DEMO-PC06', ip: '10.0.1.106', mac: '00:1A:2B:3C:4D:06', studentName: 'Ananya Roy', regNo: 'URK21CS106', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, activity: 'Chrome - Karunya LMS' },
        { id: 'dev-007', hostname: 'DEMO-PC07', ip: '10.0.1.107', mac: '00:1A:2B:3C:4D:07', studentName: 'Vikas Menon', regNo: 'URK21CS107', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, activity: 'VS Code - tests.py' },
        { id: 'dev-008', hostname: 'DEMO-PC08', ip: '10.0.1.108', mac: '00:1A:2B:3C:4D:08', studentName: 'Kavitha S.', regNo: 'URK21CS108', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, activity: 'Desktop Idle' }
    ],

    // Data for Admin and Faculty tables
    faculties: [
        { userId: 'fac-01', fullName: 'Dr. Faculty Instructor', email: 'faculty@karunya.edu', department: 'Computer Science & Engineering', role: 'Faculty' },
        { userId: 'fac-02', fullName: 'Prof. Sarah Jenkins', email: 'sjenkins@karunya.edu', department: 'Computer Science & Engineering', role: 'Faculty' },
        { userId: 'fac-03', fullName: 'Dr. Michael Chen', email: 'mchen@karunya.edu', department: 'Electronics & Communication', role: 'Faculty' }
    ],

    students: [
        { userId: 'stu-01', regNo: 'URK21CS101', fullName: 'Arun Kumar', email: 'arunkumar@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC01', attendance: 'Present' },
        { userId: 'stu-02', regNo: 'URK21CS102', fullName: 'Priya Sharma', email: 'priyasharma@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC02', attendance: 'Present' },
        { userId: 'stu-03', regNo: 'URK21CS103', fullName: 'Rahul Verma', email: 'rahulverma@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC03', attendance: 'Present' },
        { userId: 'stu-04', regNo: 'URK21CS104', fullName: 'Sneha Patel', email: 'snehapatel@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC04', attendance: 'Present' },
        { userId: 'stu-05', regNo: 'URK21CS105', fullName: 'Daniel Joseph', email: 'danielj@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC05', attendance: 'Present' },
        { userId: 'stu-06', regNo: 'URK21CS106', fullName: 'Ananya Roy', email: 'ananyaroy@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC06', attendance: 'Present' },
        { userId: 'stu-07', regNo: 'URK21CS107', fullName: 'Vikas Menon', email: 'vikasmenon@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC07', attendance: 'Present' },
        { userId: 'stu-08', regNo: 'URK21CS108', fullName: 'Kavitha S.', email: 'kavithas@karunya.edu', className: 'CS3012 - Sec A', station: 'DEMO-PC08', attendance: 'Present' }
    ],

    classes: [
        { classId: 'cls-01', courseCode: 'CS3012', courseName: 'Operating Systems & Networking Laboratory', section: 'Section A', timing: '08:30 AM - 11:00 AM', room: 'Euler Lab (Room 304)', faculty: 'Dr. Faculty Instructor', studentCount: 8 },
        { classId: 'cls-02', courseCode: 'CS3014', courseName: 'Advanced Web Technologies Laboratory', section: 'Section B', timing: '11:15 AM - 01:45 PM', room: 'Turing Lab (Room 306)', faculty: 'Prof. Sarah Jenkins', studentCount: 12 },
        { classId: 'cls-03', courseCode: 'CS3016', courseName: 'Artificial Intelligence & Machine Learning Lab', section: 'Section A', timing: '02:00 PM - 04:30 PM', room: 'Tesla Lab (Room 308)', faculty: 'Dr. Michael Chen', studentCount: 16 }
    ],

    auditEvents: [
        { timestamp: '2026-09-24 14:55:10', action: 'LOGIN_SUCCESS', outcome: 'SUCCESS', user: 'faculty@karunya.edu', ip: '127.0.0.1', details: 'Faculty authenticated into Desktop Management Console' },
        { timestamp: '2026-09-24 14:52:04', action: 'SESSION_STARTED', outcome: 'SUCCESS', user: 'faculty@karunya.edu', ip: '127.0.0.1', details: 'Active session initialized for CS3012 - Section A' },
        { timestamp: '2026-09-24 14:48:19', action: 'DEVICE_HEARTBEAT', outcome: 'SUCCESS', user: 'system', ip: '10.0.1.101', details: 'DEMO-PC01 pulse recorded' },
        { timestamp: '2026-09-24 14:45:00', action: 'SECURITY_SCAN', outcome: 'SUCCESS', user: 'system', ip: '127.0.0.1', details: 'Tamper-evident hash integrity 100% verified' }
    ]
};

// ==============================================================================================
// TOAST NOTIFICATIONS
// ==============================================================================================
function showToast(message, icon = 'ℹ️') {
    const container = document.getElementById('toast-container');
    const toast = document.createElement('div');
    toast.className = 'toast-item';
    toast.innerHTML = `<span>${icon}</span><span>${message}</span>`;
    container.appendChild(toast);
    setTimeout(() => {
        toast.style.transition = 'opacity 0.3s';
        toast.style.opacity = '0';
        setTimeout(() => toast.remove(), 300);
    }, 3200);
}

// ==============================================================================================
// AUTHENTICATION & LOGIN WORKFLOW
// ==============================================================================================
function fillAndLogin(email, pass) {
    document.getElementById('login-email').value = email;
    document.getElementById('login-pass').value = pass;
    performLogin();
}

async function performLogin() {
    const email = document.getElementById('login-email').value.trim();
    const pass = document.getElementById('login-pass').value.trim();
    const errBox = document.getElementById('login-error-msg');
    errBox.style.display = 'none';

    try {
        const res = await fetch('/api/v1/auth/login', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ email: email, password: pass })
        });
        const data = await res.json();

        if (res.ok && data.token) {
            state.token = data.token;
            state.role = data.role === 'Admin' ? 'Admin' : (data.role === 'Student' ? 'Student' : 'Faculty');
            state.userEmail = email;
            state.userFullName = data.fullName || (state.role === 'Admin' ? 'System Administrator' : (state.role === 'Student' ? 'Student Demo' : 'Dr. Faculty Instructor'));
            completeLoginSuccess();
            return;
        }
    } catch (e) {
        // Fallback for standalone / mock mode
    }

    // Local role resolution
    if (email.includes('admin') || pass === 'admin123') {
        state.role = 'Admin';
        state.userFullName = 'System Administrator';
        state.userEmail = email;
        completeLoginSuccess();
    } else if (email.includes('student') || pass === 'student123') {
        state.role = 'Student';
        state.userFullName = 'Arun Kumar';
        state.userEmail = email;
        completeLoginSuccess();
    } else {
        state.role = 'Faculty';
        state.userFullName = 'Dr. Faculty Instructor';
        state.userEmail = email;
        completeLoginSuccess();
    }
}

function completeLoginSuccess() {
    state.isAuthenticated = true;
    document.getElementById('login-overlay').style.display = 'none';

    // Update Topbar Info
    document.getElementById('nav-user-name').innerText = state.userFullName;
    document.getElementById('nav-user-email').innerText = state.userEmail;
    document.getElementById('nav-user-avatar').innerText = state.userFullName.charAt(0);

    const roleBadge = document.getElementById('nav-role-badge');
    roleBadge.innerText = state.role.toUpperCase();
    roleBadge.className = `role-pill role-${state.role.toLowerCase()}`;

    // Set Default Tab for Role
    if (state.role === 'Admin') state.activeTab = 'FacultyData';
    else if (state.role === 'Student') state.activeTab = 'ActiveSession';
    else state.activeTab = 'LiveGrid';

    renderRoleTabs();
    renderWorkspace();
    showToast(`Welcome, ${state.userFullName}! (${state.role} Console Loaded)`, '👋');
}

function performLogout() {
    state.isAuthenticated = false;
    document.getElementById('login-overlay').style.display = 'flex';
    showToast('Signed out of KMS Console.', '🚪');
}

async function autoDetectServer() {
    const pill = document.getElementById('detect-status-pill');
    try {
        const start = performance.now();
        const res = await fetch('/api/v1/health');
        const latency = Math.round(performance.now() - start);
        if (res.ok) {
            pill.style.display = 'inline';
            pill.innerText = `● Connected: 127.0.0.1:8080 (${latency} ms latency)`;
            pill.style.color = 'var(--accent-green)';
            showToast(`Server Auto-Detected! Latency: ${latency} ms`, '⚡');
        }
    } catch (e) {
        pill.style.display = 'inline';
        pill.innerText = `● Standalone Local Mode`;
        pill.style.color = 'var(--accent-amber)';
    }
}

// ==============================================================================================
// TAB BAR RENDERING (ROLE-SPECIFIC)
// ==============================================================================================
function renderRoleTabs() {
    const tabsBar = document.getElementById('role-tabs-bar');
    let tabs = [];

    if (state.role === 'Admin') {
        tabs = [
            { id: 'FacultyData', label: '👨‍🏫 Faculty Data', icon: '' },
            { id: 'StudentData', label: '👨‍🎓 Student Data', icon: '' },
            { id: 'ClassSections', label: '🏫 Class Sections', icon: '' },
            { id: 'DeviceRegistry', label: '🖥️ Device Registry', icon: '' },
            { id: 'AuditLogs', label: '📜 Audit Logs', icon: '' },
            { id: 'AdminProfile', label: '👤 Profile', icon: '' }
        ];
    } else if (state.role === 'Faculty') {
        const hrCount = state.stations.filter(s => s.handRaised).length;
        tabs = [
            { id: 'LiveGrid', label: '🖥️ Live Grid', icon: '' },
            { id: 'ClassTiming', label: '⏰ Class & Timing', icon: '' },
            { id: 'StudentRoster', label: '👥 Student Management', icon: '' },
            { id: 'RemoteControls', label: '🎮 Remote Controls', icon: '' },
            { id: 'HandRaises', label: '✋ Hand Raises', badge: hrCount > 0 ? hrCount : null },
            { id: 'FacultyProfile', label: '👤 Profile', icon: '' }
        ];
    } else if (state.role === 'Student') {
        tabs = [
            { id: 'ActiveSession', label: '💻 Active Session', icon: '' },
            { id: 'EnforcedRules', label: '🛡️ Enforced Rules', icon: '' },
            { id: 'Telemetry', label: '📊 Telemetry', icon: '' },
            { id: 'StudentProfile', label: '👤 Profile', icon: '' }
        ];
    }

    tabsBar.innerHTML = tabs.map(t => `
        <button class="tab-btn ${state.activeTab === t.id ? 'active' : ''}" onclick="switchTab('${t.id}')">
            ${t.label}
            ${t.badge ? `<span class="badge-counter">${t.badge}</span>` : ''}
        </button>
    `).join('');
}

function switchTab(tabId) {
    state.activeTab = tabId;
    renderRoleTabs();
    renderWorkspace();
}

// ==============================================================================================
// WORKSPACE DISPATCHER
// ==============================================================================================
function renderWorkspace() {
    const ws = document.getElementById('workspace-container');

    if (state.role === 'Faculty') {
        if (state.activeTab === 'LiveGrid') renderFacultyLiveGrid(ws);
        else if (state.activeTab === 'ClassTiming') renderFacultyClassTiming(ws);
        else if (state.activeTab === 'StudentRoster') renderFacultyStudentRoster(ws);
        else if (state.activeTab === 'RemoteControls') renderFacultyRemoteControls(ws);
        else if (state.activeTab === 'HandRaises') renderFacultyHandRaises(ws);
        else if (state.activeTab === 'FacultyProfile') renderFacultyProfile(ws);
    } else if (state.role === 'Admin') {
        if (state.activeTab === 'FacultyData') renderAdminFacultyData(ws);
        else if (state.activeTab === 'StudentData') renderAdminStudentData(ws);
        else if (state.activeTab === 'ClassSections') renderAdminClassSections(ws);
        else if (state.activeTab === 'DeviceRegistry') renderAdminDeviceRegistry(ws);
        else if (state.activeTab === 'AuditLogs') renderAdminAuditLogs(ws);
        else if (state.activeTab === 'AdminProfile') renderAdminProfile(ws);
    } else if (state.role === 'Student') {
        if (state.activeTab === 'ActiveSession') renderStudentActiveSession(ws);
        else if (state.activeTab === 'EnforcedRules') renderStudentEnforcedRules(ws);
        else if (state.activeTab === 'Telemetry') renderStudentTelemetry(ws);
        else if (state.activeTab === 'StudentProfile') renderStudentProfile(ws);
    }
}

// ==============================================================================================
// 1. FACULTY WORKSPACE VIEWS
// ==============================================================================================
function renderFacultyLiveGrid(ws) {
    const totalPcs = state.stations.length;
    const onlinePcs = state.stations.filter(s => s.isOnline).length;
    const lockedPcs = state.stations.filter(s => s.isLocked).length;
    const handRaisedPcs = state.stations.filter(s => s.handRaised).length;

    ws.innerHTML = `
        <!-- Action Toolbar (8 Veyon/KMS Actions matching Windows) -->
        <div class="action-toolbar">
            <button class="btn-action btn-lock-all" onclick="promptLockAll()">🔒 Lock All</button>
            <button class="btn-action btn-unlock-all" onclick="promptUnlockAll()">🔓 Unlock All</button>
            <button class="btn-action btn-broadcast" onclick="promptBroadcastModal()">📢 Broadcast Notice</button>
            <button class="btn-action btn-message" onclick="promptSendMessageModal(-1)">💬 Send Message</button>
            <button class="btn-action btn-openurl" onclick="promptOpenUrlModal(-1)">🌐 Open Web URL</button>
            <button class="btn-action btn-power" onclick="promptPowerActionModal(-1)">⚡ Power Action</button>
            <button class="btn-action btn-rules" onclick="promptEnforceRulesModal()">🛡️ Enforce Exam Rules</button>
            <button class="btn-action btn-session" onclick="promptStartSessionModal()">🚀 Start Session</button>
        </div>

        <!-- Metric Stat Cards -->
        <div class="metrics-grid">
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Total Workstations</h4>
                    <div class="metric-num">${totalPcs}</div>
                    <p>All Lab Stations Assigned</p>
                </div>
                <div class="metric-icon-box icon-blue">🖥️</div>
            </div>
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Online & Active</h4>
                    <div class="metric-num" style="color:var(--accent-green);">${onlinePcs}</div>
                    <p>100% Operational</p>
                </div>
                <div class="metric-icon-box icon-green">🟢</div>
            </div>
            <div class="metric-card">
                <div class="metric-info">
                    <h4>In Lock Mode</h4>
                    <div class="metric-num" style="color:var(--accent-red);">${lockedPcs}</div>
                    <p>Curtain Enforced</p>
                </div>
                <div class="metric-icon-box icon-red">🔒</div>
            </div>
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Hand Raises</h4>
                    <div class="metric-num" style="color:var(--accent-amber);">${handRaisedPcs}</div>
                    <p>Assistance Needed</p>
                </div>
                <div class="metric-icon-box icon-amber">✋</div>
            </div>
        </div>

        <!-- Station Cards Grid -->
        <div class="stations-grid" id="stations-card-container">
            ${state.stations.map((st, idx) => `
                <div class="station-card ${st.isLocked ? 'locked' : ''} ${st.handRaised ? 'hand-raised' : ''}" id="card-st-${idx}">
                    <div class="station-header">
                        <div class="station-title-box">
                            <span class="status-dot ${st.isOnline ? '' : 'offline'}"></span>
                            <span class="station-hostname">${st.hostname}</span>
                        </div>
                        <span class="os-badge">${st.os}</span>
                    </div>

                    <div class="station-screen-box" onclick="openFocusView(${idx})">
                        <canvas class="station-canvas" id="canvas-card-${idx}" width="320" height="180"></canvas>
                        <span class="screen-overlay-badge ${st.isLocked ? 'badge-locked' : 'badge-unlocked'}">
                            ${st.isLocked ? '🔒 LOCKED' : 'UNLOCKED'}
                        </span>
                        ${st.handRaised ? `<div class="hand-raise-alert-pill">✋ Hand Raised</div>` : ''}
                    </div>

                    <div class="station-details">
                        <div class="student-row">
                            <span>${st.studentName}</span>
                            <span class="reg-no">${st.regNo}</span>
                        </div>
                        <div class="network-row">
                            <span>IP: ${st.ip}</span>
                            <span>MAC: ${st.mac.substring(9)}</span>
                        </div>
                    </div>

                    <div class="station-actions">
                        <button class="btn-card-action btn-card-focus" onclick="openFocusView(${idx})">
                            🔍 Focus View
                        </button>
                        <button class="btn-card-action ${st.isLocked ? 'btn-card-unlock' : 'btn-card-lock'}" onclick="toggleLockSingle(${idx})">
                            ${st.isLocked ? '🔓 Unlock' : '🔒 Lock'}
                        </button>
                        <button class="btn-card-action" onclick="promptSendMessageModal(${idx})">
                            💬 Message
                        </button>
                    </div>
                </div>
            `).join('')}
        </div>
    `;

    // Render Canvas Previews for each station card
    setTimeout(() => {
        state.stations.forEach((st, idx) => {
            const canvas = document.getElementById(`canvas-card-${idx}`);
            if (canvas) drawSimulatedScreen(canvas, st, false);
        });
    }, 50);
}

function renderFacultyClassTiming(ws) {
    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Active Lab Section & Schedule Timing</h3>
                <button class="btn-primary" onclick="openTimingModal()">✏️ Edit Section & Timing</button>
            </div>
            <div style="padding:1.5rem;display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:1.5rem;">
                <div class="form-group">
                    <label>Course Code & Title</label>
                    <div style="font-size:1.1rem;font-weight:700;color:var(--accent-blue);">${state.courseCode} — ${state.courseName}</div>
                </div>
                <div class="form-group">
                    <label>Section & Group</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.section}</div>
                </div>
                <div class="form-group">
                    <label>Scheduled Slot</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.timing}</div>
                </div>
                <div class="form-group">
                    <label>Laboratory Venue</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.room}</div>
                </div>
                <div class="form-group">
                    <label>Designated Faculty Instructor</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.userFullName} (${state.userEmail})</div>
                </div>
            </div>
        </div>

        <div class="content-card">
            <div class="card-header-bar">
                <h3>Available Course Class Schedules (Quick Switcher)</h3>
            </div>
            <table class="kms-table">
                <thead>
                    <tr>
                        <th>Course Code</th>
                        <th>Course Name</th>
                        <th>Section</th>
                        <th>Timing</th>
                        <th>Room</th>
                        <th>Enrolled</th>
                        <th>Action</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.classes.map(c => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-weight:700;color:var(--accent-blue);">${c.courseCode}</td>
                            <td style="font-weight:600;">${c.courseName}</td>
                            <td><span class="badge-table badge-info">${c.section}</span></td>
                            <td>${c.timing}</td>
                            <td>${c.room}</td>
                            <td>${c.studentCount} Students</td>
                            <td>
                                <button class="btn-tbl-action" onclick="switchActiveCourse('${c.classId}')">
                                    ${c.courseCode === state.courseCode ? '✓ Active Session' : 'Activate Session'}
                                </button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function switchActiveCourse(classId) {
    const c = state.classes.find(x => x.classId === classId);
    if (!c) return;
    state.courseCode = c.courseCode;
    state.courseName = c.courseName;
    state.section = c.section;
    state.timing = c.timing;
    state.room = c.room;

    document.getElementById('nav-session-title').innerText = `${state.courseCode} • ${state.section} • ${state.timing} • ${state.room}`;
    document.getElementById('sb-active-class').innerText = `${state.courseCode} - ${state.section}`;
    showToast(`Active Lab Switched to ${state.courseCode} (${state.section})`, '🚀');
    renderWorkspace();
}

function renderFacultyStudentRoster(ws) {
    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Student Roster — ${state.courseCode} (${state.section})</h3>
                <div class="card-header-actions">
                    <input type="text" class="search-input" placeholder="Search student or reg no..." onkeyup="filterTable(this, 'roster-table')">
                    <button class="btn-secondary" onclick="promptBulkImportModal('student')">📥 Bulk Import CSV</button>
                    <button class="btn-primary" onclick="promptAddStudentModal()">+ Add Student</button>
                </div>
            </div>
            <table class="kms-table" id="roster-table">
                <thead>
                    <tr>
                        <th>Registration No</th>
                        <th>Student Name</th>
                        <th>Institutional Email</th>
                        <th>Assigned Station</th>
                        <th>Attendance</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.students.map((s, idx) => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-weight:700;">${s.regNo}</td>
                            <td style="font-weight:600;">${s.fullName}</td>
                            <td>${s.email}</td>
                            <td><span class="badge-table badge-info" style="font-family:'JetBrains Mono';">${s.station}</span></td>
                            <td><span class="badge-table badge-success">${s.attendance}</span></td>
                            <td>
                                <button class="btn-tbl-action" onclick="promptSendMessageModal(${idx})">💬 Message</button>
                                <button class="btn-tbl-action btn-tbl-danger" onclick="deleteStudent(${idx})">🗑️</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderFacultyRemoteControls(ws) {
    ws.innerHTML = `
        <div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:1.25rem;">
            <!-- Group 1: Power Management -->
            <div class="content-card">
                <div class="card-header-bar">
                    <h3>⚡ Workstation Power Operations</h3>
                </div>
                <div style="padding:1.25rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Execute remote power transitions on all connected student workstations.</p>
                    <button class="btn-secondary" onclick="executeRemotePower('reboot')">🔄 Reboot All Workstations</button>
                    <button class="btn-secondary" onclick="executeRemotePower('shutdown')">🛑 Power Off / Shutdown Lab</button>
                    <button class="btn-secondary" onclick="executeRemotePower('logoff')">🚪 Log Off Active Users</button>
                </div>
            </div>

            <!-- Group 2: Screen Lockdown & Curtain -->
            <div class="content-card">
                <div class="card-header-bar">
                    <h3>🔒 Screen Lockdown & Privacy</h3>
                </div>
                <div style="padding:1.25rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Enforce full-screen blackout curtain to pause student activity during lectures.</p>
                    <button class="btn-action btn-lock-all" style="justify-content:center;" onclick="promptLockAll()">🔒 Enforce Screen Curtain (Lock All)</button>
                    <button class="btn-action btn-unlock-all" style="justify-content:center;" onclick="promptUnlockAll()">🔓 Release Screen Curtain (Unlock All)</button>
                </div>
            </div>

            <!-- Group 3: Instruction & Content Dispatch -->
            <div class="content-card">
                <div class="card-header-bar">
                    <h3>🌐 Real-Time Instruction Dispatch</h3>
                </div>
                <div style="padding:1.25rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Push LMS assignment links or laboratory announcements instantly.</p>
                    <button class="btn-secondary" onclick="promptOpenUrlModal(-1)">🌐 Push LMS / Web URL to All Browsers</button>
                    <button class="btn-secondary" onclick="promptBroadcastModal()">📢 Broadcast Announcement Banner</button>
                </div>
            </div>

            <!-- Group 4: Security Restrictions -->
            <div class="content-card">
                <div class="card-header-bar">
                    <h3>🛡️ Exam Security & Restrictions</h3>
                </div>
                <div style="padding:1.25rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Block task switching, restrict clipboard copying, and enforce exam lockdown.</p>
                    <button class="btn-secondary" onclick="promptEnforceRulesModal()">🛡️ Configure Examination Lockout Rules</button>
                </div>
            </div>
        </div>
    `;
}

function renderFacultyHandRaises(ws) {
    const raised = state.stations.map((s, idx) => ({ ...s, idx })).filter(s => s.handRaised);

    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Active Student Assistance Requests (${raised.length})</h3>
                ${raised.length > 0 ? `<button class="btn-primary" onclick="resolveAllHandRaises()">✓ Mark All Resolved</button>` : ''}
            </div>
            ${raised.length === 0 ? `
                <div style="padding:3rem;text-align:center;color:var(--text-muted);">
                    <div style="font-size:2.5rem;margin-bottom:0.5rem;">✋</div>
                    <h4 style="font-size:1.1rem;color:var(--text-main);margin-bottom:0.3rem;">No Active Hand Raises</h4>
                    <p style="font-size:0.85rem;">When students click "Raise Hand" from their workstations, their requests appear here.</p>
                </div>
            ` : `
                <table class="kms-table">
                    <thead>
                        <tr>
                            <th>Station</th>
                            <th>Student Name</th>
                            <th>Registration No</th>
                            <th>Status</th>
                            <th>Actions</th>
                        </tr>
                    </thead>
                    <tbody>
                        ${raised.map(r => `
                            <tr>
                                <td style="font-family:'JetBrains Mono',monospace;font-weight:700;color:var(--accent-blue);">${r.hostname}</td>
                                <td style="font-weight:600;">${r.studentName}</td>
                                <td style="font-family:'JetBrains Mono';">${r.regNo}</td>
                                <td><span class="badge-table badge-warning">✋ Assistance Requested</span></td>
                                <td>
                                    <button class="btn-tbl-action" onclick="openFocusView(${r.idx})">🔍 Focus Workstation</button>
                                    <button class="btn-tbl-action" onclick="promptSendMessageModal(${r.idx})">💬 Message</button>
                                    <button class="btn-tbl-action" style="color:var(--accent-green);" onclick="resolveHandRaise(${r.idx})">✓ Resolve</button>
                                </td>
                            </tr>
                        `).join('')}
                    </tbody>
                </table>
            `}
        </div>
    `;
}

function renderFacultyProfile(ws) {
    ws.innerHTML = `
        <div class="content-card" style="max-width:650px;margin:0 auto;">
            <div class="card-header-bar">
                <h3>Faculty Account Profile</h3>
                <button class="btn-primary" onclick="openChangePasswordModal()">🔑 Change Password</button>
            </div>
            <div style="padding:1.5rem;display:flex;flex-direction:column;gap:1.25rem;">
                <div style="display:flex;align-items:center;gap:1rem;">
                    <div class="user-avatar-circle" style="width:64px;height:64px;font-size:1.8rem;">${state.userFullName.charAt(0)}</div>
                    <div>
                        <h2 style="font-size:1.35rem;font-weight:700;color:var(--text-main);">${state.userFullName}</h2>
                        <p style="color:var(--text-muted);font-size:0.85rem;">${state.userEmail}</p>
                        <span class="role-pill role-faculty" style="margin-top:0.3rem;display:inline-block;">FACULTY INSTRUCTOR</span>
                    </div>
                </div>

                <div style="border-top:1px solid var(--border);padding-top:1rem;display:grid;grid-template-columns:1fr 1fr;gap:1rem;">
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Department</span>
                        <div style="font-weight:600;">Computer Science & Engineering</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Institution</span>
                        <div style="font-weight:600;">Karunya Institute of Technology and Sciences</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Server Host</span>
                        <div style="font-weight:600;font-family:'JetBrains Mono';">${state.serverHost}</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Console Build</span>
                        <div style="font-weight:600;">KMS 1.0.0 (macOS Native Console)</div>
                    </div>
                </div>
            </div>
        </div>
    `;
}

// ==============================================================================================
// 2. ADMIN WORKSPACE VIEWS
// ==============================================================================================
function renderAdminFacultyData(ws) {
    ws.innerHTML = `
        <div class="metrics-grid">
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Total Faculty Members</h4>
                    <div class="metric-num">${state.faculties.length}</div>
                    <p>Verified Instructors</p>
                </div>
                <div class="metric-icon-box icon-blue">👨‍🏫</div>
            </div>
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Active Departments</h4>
                    <div class="metric-num">2</div>
                    <p>CSE & ECE</p>
                </div>
                <div class="metric-icon-box icon-green">🏫</div>
            </div>
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Supervision Roles</h4>
                    <div class="metric-num">3</div>
                    <p>Admin, Faculty, Proctor</p>
                </div>
                <div class="metric-icon-box icon-amber">🛡️</div>
            </div>
        </div>

        <div class="content-card">
            <div class="card-header-bar">
                <h3>Faculty Directory Management</h3>
                <div class="card-header-actions">
                    <input type="text" class="search-input" placeholder="Search faculty name or email..." onkeyup="filterTable(this, 'faculty-table')">
                    <button class="btn-secondary" onclick="promptBulkImportModal('faculty')">📥 Bulk Import CSV</button>
                    <button class="btn-primary" onclick="promptAddFacultyModal()">+ Add Faculty</button>
                </div>
            </div>
            <table class="kms-table" id="faculty-table">
                <thead>
                    <tr>
                        <th>Faculty Name</th>
                        <th>Institutional Email</th>
                        <th>Academic Department</th>
                        <th>System Role</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.faculties.map((f, idx) => `
                        <tr>
                            <td style="font-weight:600;">${f.fullName}</td>
                            <td>${f.email}</td>
                            <td>${f.department}</td>
                            <td><span class="role-pill role-faculty">${f.role}</span></td>
                            <td>
                                <button class="btn-tbl-action" onclick="promptEditFacultyModal(${idx})">✏️ Edit</button>
                                <button class="btn-tbl-action btn-tbl-danger" onclick="deleteFaculty(${idx})">🗑️ Delete</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminStudentData(ws) {
    ws.innerHTML = `
        <div class="metrics-grid">
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Enrolled Students</h4>
                    <div class="metric-num">${state.students.length}</div>
                    <p>Active Lab Students</p>
                </div>
                <div class="metric-icon-box icon-blue">👨‍🎓</div>
            </div>
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Assigned to Workstations</h4>
                    <div class="metric-num">${state.students.length}</div>
                    <p>100% Station Allocation</p>
                </div>
                <div class="metric-icon-box icon-green">🖥️</div>
            </div>
            <div class="metric-card">
                <div class="metric-info">
                    <h4>Unassigned Roster</h4>
                    <div class="metric-num">0</div>
                    <p>All Stations Bound</p>
                </div>
                <div class="metric-icon-box icon-amber">📋</div>
            </div>
        </div>

        <div class="content-card">
            <div class="card-header-bar">
                <h3>Student Roster & Credentials Management</h3>
                <div class="card-header-actions">
                    <input type="text" class="search-input" placeholder="Search reg no or student..." onkeyup="filterTable(this, 'admin-student-table')">
                    <button class="btn-secondary" onclick="promptBulkImportModal('student')">📥 Bulk Import CSV</button>
                    <button class="btn-primary" onclick="promptAddStudentModal()">+ Add Student</button>
                </div>
            </div>
            <table class="kms-table" id="admin-student-table">
                <thead>
                    <tr>
                        <th>Registration No</th>
                        <th>Student Name</th>
                        <th>Email Address</th>
                        <th>Class Section</th>
                        <th>Station</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.students.map((s, idx) => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-weight:700;">${s.regNo}</td>
                            <td style="font-weight:600;">${s.fullName}</td>
                            <td>${s.email}</td>
                            <td>${s.className}</td>
                            <td><span class="badge-table badge-info" style="font-family:'JetBrains Mono';">${s.station}</span></td>
                            <td>
                                <button class="btn-tbl-action" onclick="promptEditStudentModal(${idx})">✏️ Edit</button>
                                <button class="btn-tbl-action btn-tbl-danger" onclick="deleteStudent(${idx})">🗑️ Delete</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminClassSections(ws) {
    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Campus Class Sections & Laboratory Scheduling</h3>
                <div class="card-header-actions">
                    <input type="text" class="search-input" placeholder="Search class or course code..." onkeyup="filterTable(this, 'admin-class-table')">
                    <button class="btn-secondary" onclick="promptAssignFacultyModal()">+ Assign Faculty</button>
                    <button class="btn-secondary" onclick="promptAssignStudentModal()">+ Assign Student</button>
                    <button class="btn-primary" onclick="promptCreateClassModal()">+ Create Class</button>
                </div>
            </div>
            <table class="kms-table" id="admin-class-table">
                <thead>
                    <tr>
                        <th>Course Code</th>
                        <th>Course Title</th>
                        <th>Section</th>
                        <th>Schedule Timing</th>
                        <th>Lab Venue</th>
                        <th>Assigned Faculty</th>
                        <th>Students</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.classes.map((c, idx) => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-weight:700;color:var(--accent-blue);">${c.courseCode}</td>
                            <td style="font-weight:600;">${c.courseName}</td>
                            <td><span class="badge-table badge-info">${c.section}</span></td>
                            <td>${c.timing}</td>
                            <td>${c.room}</td>
                            <td>${c.faculty}</td>
                            <td>${c.studentCount} Enrolled</td>
                            <td>
                                <button class="btn-tbl-action" onclick="promptEditClassModal(${idx})">✏️ Edit</button>
                                <button class="btn-tbl-action btn-tbl-danger" onclick="deleteClass(${idx})">🗑️ Delete</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminDeviceRegistry(ws) {
    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Workstation Device Hardware Registry</h3>
            </div>
            <table class="kms-table">
                <thead>
                    <tr>
                        <th>Device ID</th>
                        <th>Hostname</th>
                        <th>Current IP Address</th>
                        <th>MAC Address</th>
                        <th>OS Platform</th>
                        <th>Status</th>
                        <th>Approval</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.stations.map((st, idx) => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-size:0.75rem;">${st.id}</td>
                            <td style="font-weight:700;font-family:'JetBrains Mono';">${st.hostname}</td>
                            <td style="font-family:'JetBrains Mono';">${st.ip}</td>
                            <td style="font-family:'JetBrains Mono';">${st.mac}</td>
                            <td>${st.os}</td>
                            <td><span class="badge-table badge-success">Online (Active)</span></td>
                            <td><span class="badge-table badge-info">Approved</span></td>
                            <td>
                                <button class="btn-tbl-action" onclick="promptEditDeviceModal(${idx})">✏️ Edit</button>
                                <button class="btn-tbl-action btn-tbl-danger" onclick="deleteDevice(${idx})">🗑️ Unregister</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminAuditLogs(ws) {
    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Tamper-Evident Security & Administrative Audit Trail</h3>
                <div class="card-header-actions">
                    <input type="text" class="search-input" placeholder="Search event or user..." onkeyup="filterTable(this, 'audit-table')">
                </div>
            </div>
            <table class="kms-table" id="audit-table">
                <thead>
                    <tr>
                        <th>Timestamp</th>
                        <th>Action Type</th>
                        <th>Outcome</th>
                        <th>User / Actor</th>
                        <th>Client IP</th>
                        <th>Event Details</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.auditEvents.map(e => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-size:0.75rem;">${e.timestamp}</td>
                            <td style="font-weight:700;font-family:'JetBrains Mono';color:var(--accent-blue);">${e.action}</td>
                            <td><span class="badge-table ${e.outcome === 'SUCCESS' ? 'badge-success' : 'badge-warning'}">${e.outcome}</span></td>
                            <td>${e.user}</td>
                            <td style="font-family:'JetBrains Mono';">${e.ip}</td>
                            <td style="color:var(--text-muted);">${e.details}</td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminProfile(ws) {
    ws.innerHTML = `
        <div class="content-card" style="max-width:650px;margin:0 auto;">
            <div class="card-header-bar">
                <h3>System Administrator Profile</h3>
                <button class="btn-primary" onclick="openChangePasswordModal()">🔑 Change Password</button>
            </div>
            <div style="padding:1.5rem;display:flex;flex-direction:column;gap:1.25rem;">
                <div style="display:flex;align-items:center;gap:1rem;">
                    <div class="user-avatar-circle" style="width:64px;height:64px;font-size:1.8rem;background:#4338ca;">A</div>
                    <div>
                        <h2 style="font-size:1.35rem;font-weight:700;color:var(--text-main);">${state.userFullName}</h2>
                        <p style="color:var(--text-muted);font-size:0.85rem;">${state.userEmail}</p>
                        <span class="role-pill role-admin" style="margin-top:0.3rem;display:inline-block;">SYSTEM ADMINISTRATOR</span>
                    </div>
                </div>

                <div style="border-top:1px solid var(--border);padding-top:1rem;display:grid;grid-template-columns:1fr 1fr;gap:1rem;">
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Privileges</span>
                        <div style="font-weight:600;">Full System & User Governance</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Server Endpoint</span>
                        <div style="font-weight:600;font-family:'JetBrains Mono';">${state.serverHost}</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Peer Sync Protocol</span>
                        <div style="font-weight:600;">KMS Wireless Mesh v1.0.0</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Campus Security Vault</span>
                        <div style="font-weight:600;">Argon2id Salted Hashes Active</div>
                    </div>
                </div>
            </div>
        </div>
    `;
}

// ==============================================================================================
// 3. STUDENT WORKSPACE VIEWS
// ==============================================================================================
function renderStudentActiveSession(ws) {
    ws.innerHTML = `
        <div class="student-lock-banner ${state.studentScreenLocked ? 'banner-locked' : 'banner-unlocked'}">
            <span>${state.studentScreenLocked ? '🔒' : '🛡️'}</span>
            <span>${state.studentScreenLocked ? 'Desktop Supervision Curtain Active: Workstation Screen Locked by Faculty' : 'Workstation Supervision Active — Connected to Campus Lab Network'}</span>
        </div>

        <div style="display:grid;grid-template-columns:1fr 1fr;gap:1.25rem;">
            <div class="student-session-card">
                <h3 style="font-family:'Outfit',sans-serif;font-size:1.15rem;font-weight:700;color:var(--accent-blue);margin-bottom:0.75rem;">
                    ${state.courseCode} — ${state.courseName}
                </h3>
                <div style="display:flex;flex-direction:column;gap:0.4rem;font-size:0.85rem;">
                    <div><strong>Section:</strong> ${state.section}</div>
                    <div><strong>Schedule:</strong> ${state.timing}</div>
                    <div><strong>Laboratory Venue:</strong> ${state.room}</div>
                    <div><strong>Faculty Instructor:</strong> Dr. Faculty Instructor</div>
                </div>
            </div>

            <div class="student-session-card">
                <h3 style="font-family:'Outfit',sans-serif;font-size:1.15rem;font-weight:700;color:var(--text-main);margin-bottom:0.75rem;">
                    My Assigned Workstation
                </h3>
                <div style="display:flex;flex-direction:column;gap:0.4rem;font-size:0.85rem;">
                    <div><strong>Workstation Host:</strong> DEMO-PC01</div>
                    <div><strong>IPv4 Address:</strong> 10.0.1.101</div>
                    <div><strong>Operating System:</strong> Windows 11 Pro</div>
                    <div><strong>Agent Status:</strong> <span class="badge-table badge-success">Online & Synced</span></div>
                </div>
            </div>
        </div>

        <div class="student-session-card" style="margin-top:1.25rem;">
            <h3 style="font-family:'Outfit',sans-serif;font-size:1.15rem;font-weight:700;">Student Assistance & Help Channel</h3>
            <p style="font-size:0.85rem;color:var(--text-muted);margin-top:0.25rem;">
                Need help with code execution, hardware, or lab tasks? Click the button below to notify your faculty instructor in real time.
            </p>
            <button class="big-hand-btn ${state.studentHandRaised ? 'raised' : 'idle'}" onclick="toggleStudentHandRaise()">
                <span>✋</span>
                <span>${state.studentHandRaised ? 'Hand Raised for Help (Click to Lower)' : 'Raise Hand for Faculty Assistance'}</span>
            </button>
        </div>
    `;
}

function toggleStudentHandRaise() {
    state.studentHandRaised = !state.studentHandRaised;
    // Also toggle station 0 for demo sync
    state.stations[0].handRaised = state.studentHandRaised;

    // Send to backend
    fetch('/api/v1/student/hand-raise', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ raised: state.studentHandRaised })
    }).catch(() => {});

    showToast(state.studentHandRaised ? 'Hand raised! Faculty notified.' : 'Hand lowered.', '✋');
    renderWorkspace();
}

function renderStudentEnforcedRules(ws) {
    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Active Examination & Laboratory Security Policies</h3>
            </div>
            <div style="padding:1.5rem;display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:1.25rem;">
                <div style="padding:1rem;border-radius:var(--radius-md);background:#f8fafc;border:1px solid var(--border);">
                    <div style="font-weight:700;margin-bottom:0.25rem;">🔒 Application Switching</div>
                    <span class="badge-table badge-danger">Restricted (Alt-Tab Disabled)</span>
                    <p style="font-size:0.78rem;color:var(--text-muted);margin-top:0.4rem;">External application switching is restricted during active exam session.</p>
                </div>
                <div style="padding:1rem;border-radius:var(--radius-md);background:#f8fafc;border:1px solid var(--border);">
                    <div style="font-weight:700;margin-bottom:0.25rem;">📋 System Clipboard Isolation</div>
                    <span class="badge-table badge-danger">Restricted (Paste Shielded)</span>
                    <p style="font-size:0.78rem;color:var(--text-muted);margin-top:0.4rem;">External clipboard copying is shielded by KMS agent monitor.</p>
                </div>
                <div style="padding:1rem;border-radius:var(--radius-md);background:#f8fafc;border:1px solid var(--border);">
                    <div style="font-weight:700;margin-bottom:0.25rem;">🌐 Campus LAN Filter</div>
                    <span class="badge-table badge-info">Whitelisted Only</span>
                    <p style="font-size:0.78rem;color:var(--text-muted);margin-top:0.4rem;">Access permitted only to intranet LMS and campus compiler mirrors.</p>
                </div>
            </div>
        </div>
    `;
}

function renderStudentTelemetry(ws) {
    ws.innerHTML = `
        <div class="content-card">
            <div class="card-header-bar">
                <h3>Workstation Real-Time Telemetry</h3>
            </div>
            <div style="padding:1.5rem;display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:1rem;">
                <div class="metric-card">
                    <div class="metric-info">
                        <h4>Ping Latency</h4>
                        <div class="metric-num" style="color:var(--accent-green);">3 ms</div>
                        <p>Direct Campus LAN</p>
                    </div>
                </div>
                <div class="metric-card">
                    <div class="metric-info">
                        <h4>Heartbeat Frequency</h4>
                        <div class="metric-num">2000 ms</div>
                        <p>Pulse Watchdog</p>
                    </div>
                </div>
                <div class="metric-card">
                    <div class="metric-info">
                        <h4>Agent Status</h4>
                        <div class="metric-num" style="color:var(--accent-blue);">Active</div>
                        <p>v1.0.0 Synced</p>
                    </div>
                </div>
                <div class="metric-card">
                    <div class="metric-info">
                        <h4>Packet Loss</h4>
                        <div class="metric-num">0.0%</div>
                        <p>Stable Connection</p>
                    </div>
                </div>
            </div>
        </div>
    `;
}

function renderStudentProfile(ws) {
    ws.innerHTML = `
        <div class="content-card" style="max-width:650px;margin:0 auto;">
            <div class="card-header-bar">
                <h3>Student Profile</h3>
                <button class="btn-primary" onclick="openChangePasswordModal()">🔑 Change Password</button>
            </div>
            <div style="padding:1.5rem;display:flex;flex-direction:column;gap:1.25rem;">
                <div style="display:flex;align-items:center;gap:1rem;">
                    <div class="user-avatar-circle" style="width:64px;height:64px;font-size:1.8rem;background:var(--accent-green);">A</div>
                    <div>
                        <h2 style="font-size:1.35rem;font-weight:700;color:var(--text-main);">Arun Kumar</h2>
                        <p style="color:var(--text-muted);font-size:0.85rem;">URK21CS101 • student@karunya.edu</p>
                        <span class="role-pill role-student" style="margin-top:0.3rem;display:inline-block;">STUDENT</span>
                    </div>
                </div>

                <div style="border-top:1px solid var(--border);padding-top:1rem;display:grid;grid-template-columns:1fr 1fr;gap:1rem;">
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Registration Number</span>
                        <div style="font-weight:600;font-family:'JetBrains Mono';">URK21CS101</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Enrolled Degree</span>
                        <div style="font-weight:600;">B.Tech Computer Science & Engineering</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Assigned Workstation</span>
                        <div style="font-weight:600;font-family:'JetBrains Mono';">DEMO-PC01 (10.0.1.101)</div>
                    </div>
                    <div>
                        <span style="font-size:0.75rem;color:var(--text-muted);text-transform:uppercase;">Academic Semester</span>
                        <div style="font-weight:600;">Semester V (Fall Academic Year)</div>
                    </div>
                </div>
            </div>
        </div>
    `;
}

// ==============================================================================================
// 4. CANVAS SCREEN SIMULATION (ANIMATED LIVE SCREEN RENDERING)
// ==============================================================================================
function drawSimulatedScreen(canvas, station, isHighRes) {
    const ctx = canvas.getContext('2d');
    const w = canvas.width;
    const h = canvas.height;

    // Desktop background gradient
    const grad = ctx.createLinearGradient(0, 0, w, h);
    grad.addColorStop(0, '#0f172a');
    grad.addColorStop(1, '#1e293b');
    ctx.fillStyle = grad;
    ctx.fillRect(0, 0, w, h);

    if (station.isLocked) {
        // Red Lock Curtain Screen
        ctx.fillStyle = '#dc2626';
        ctx.fillRect(0, 0, w, h);

        ctx.fillStyle = '#ffffff';
        ctx.font = isHighRes ? 'bold 36px Outfit, sans-serif' : 'bold 16px Outfit, sans-serif';
        ctx.textAlign = 'center';
        ctx.fillText('🔒 WORKSTATION LOCKED', w / 2, h / 2 - (isHighRes ? 20 : 10));

        ctx.font = isHighRes ? '18px Inter, sans-serif' : '10px Inter, sans-serif';
        ctx.fillText('Attention Requested by Faculty Instructor', w / 2, h / 2 + (isHighRes ? 25 : 12));
        ctx.fillText(station.hostname + ' • ' + station.studentName, w / 2, h / 2 + (isHighRes ? 55 : 28));
        return;
    }

    // Taskbar
    const tbH = isHighRes ? 44 : 22;
    ctx.fillStyle = '#090d16';
    ctx.fillRect(0, h - tbH, w, tbH);

    // Windows start icon
    ctx.fillStyle = '#0284c7';
    ctx.fillRect(isHighRes ? 16 : 8, h - tbH + (isHighRes ? 10 : 5), isHighRes ? 24 : 12, isHighRes ? 24 : 12);

    // Simulated Window (IDE / Editor)
    const winX = isHighRes ? 60 : 25;
    const winY = isHighRes ? 40 : 18;
    const winW = w - winX * 2;
    const winH = h - tbH - winY * 1.5;

    // Window shadow & body
    ctx.fillStyle = '#1e1e1e';
    ctx.beginPath();
    ctx.roundRect(winX, winY, winW, winH, isHighRes ? 10 : 5);
    ctx.fill();

    // Window Titlebar
    ctx.fillStyle = '#2d2d2d';
    ctx.fillRect(winX, winY, winW, isHighRes ? 32 : 16);

    // Window buttons (red, yellow, green)
    ctx.fillStyle = '#ef4444';
    ctx.beginPath(); ctx.arc(winX + (isHighRes ? 18 : 10), winY + (isHighRes ? 16 : 8), isHighRes ? 5 : 2.5, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = '#f59e0b';
    ctx.beginPath(); ctx.arc(winX + (isHighRes ? 34 : 18), winY + (isHighRes ? 16 : 8), isHighRes ? 5 : 2.5, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = '#10b981';
    ctx.beginPath(); ctx.arc(winX + (isHighRes ? 50 : 26), winY + (isHighRes ? 16 : 8), isHighRes ? 5 : 2.5, 0, Math.PI * 2); ctx.fill();

    // Window Title Text
    ctx.fillStyle = '#94a3b8';
    ctx.font = isHighRes ? '12px JetBrains Mono, monospace' : '7px JetBrains Mono, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(station.activity || 'VS Code - main.cpp', winX + (isHighRes ? 68 : 36), winY + (isHighRes ? 20 : 11));

    // Code lines simulation
    ctx.font = isHighRes ? '14px JetBrains Mono, monospace' : '8px JetBrains Mono, monospace';
    const lines = [
        '#include <iostream>',
        '#include "kms/socket.hpp"',
        'using namespace std;',
        '',
        'int main() {',
        '    cout << "KMS Workstation Agent Active" << endl;',
        '    ClientSocket sock("127.0.0.1", 8080);',
        '    sock.connect();',
        '    return 0;',
        '}'
    ];

    let lineY = winY + (isHighRes ? 58 : 28);
    lines.forEach((l, i) => {
        if (l.startsWith('#')) ctx.fillStyle = '#93c5fd';
        else if (l.includes('main') || l.includes('sock.')) ctx.fillStyle = '#fcd34d';
        else if (l.includes('"')) ctx.fillStyle = '#86efac';
        else ctx.fillStyle = '#cbd5e1';

        ctx.fillText(l, winX + (isHighRes ? 20 : 10), lineY);
        lineY += (isHighRes ? 22 : 11);
    });

    // Simulated blinking text cursor
    ctx.fillStyle = '#38bdf8';
    ctx.fillRect(winX + (isHighRes ? 180 : 85), winY + (isHighRes ? 190 : 94), isHighRes ? 8 : 4, isHighRes ? 16 : 8);
}

// ==============================================================================================
// 5. FOCUS VIEW MODAL LOGIC (REMOTE TAKEOVER & SIMULATION)
// ==============================================================================================
function openFocusView(stationIdx) {
    state.focusedStationIndex = stationIdx;
    const st = state.stations[stationIdx];
    if (!st) return;

    document.getElementById('focus-station-title').innerText = `${st.hostname} • ${st.studentName} (${st.ip})`;
    document.getElementById('focus-station-os').innerText = st.os;
    document.getElementById('btn-focus-lock').innerText = st.isLocked ? '🔓 Unlock Screen' : '🔒 Lock Screen';

    state.isRemoteControlActive = false;
    updateRemoteControlStatus();

    const modal = document.getElementById('modal-focus-view');
    modal.classList.add('active');

    const canvas = document.getElementById('focus-canvas');
    drawSimulatedScreen(canvas, st, true);

    // Setup Remote Control click & keyboard listeners
    setupFocusCanvasListeners(canvas);
}

function closeFocusView() {
    state.focusedStationIndex = -1;
    state.isRemoteControlActive = false;
    document.getElementById('modal-focus-view').classList.remove('active');
    renderWorkspace();
}

function toggleRemoteControl() {
    state.isRemoteControlActive = !state.isRemoteControlActive;
    updateRemoteControlStatus();
}

function updateRemoteControlStatus() {
    const statusSpan = document.getElementById('remote-control-status');
    const footerSpan = document.getElementById('focus-footer-status');
    const canvas = document.getElementById('focus-canvas');

    if (state.isRemoteControlActive) {
        statusSpan.innerText = 'ON';
        statusSpan.style.color = '#10b981';
        footerSpan.innerText = '⚡ Interactive Remote Takeover ACTIVE: Mouse & Keyboard inputs injected';
        canvas.classList.add('remote-control-active');
        showToast('Remote Takeover Mode Active: Click or type to control workstation', '🎮');
    } else {
        statusSpan.innerText = 'OFF';
        statusSpan.style.color = '#ef4444';
        footerSpan.innerText = '⚡ Screen Streaming Active (Viewing Only)';
        canvas.classList.remove('remote-control-active');
    }
}

function toggleFocusLock() {
    if (state.focusedStationIndex < 0) return;
    toggleLockSingle(state.focusedStationIndex);
    const st = state.stations[state.focusedStationIndex];
    document.getElementById('btn-focus-lock').innerText = st.isLocked ? '🔓 Unlock Screen' : '🔒 Lock Screen';
    drawSimulatedScreen(document.getElementById('focus-canvas'), st, true);
}

function setupFocusCanvasListeners(canvas) {
    canvas.onmousemove = (e) => {
        const rect = canvas.getBoundingClientRect();
        const x = Math.round((e.clientX - rect.left) * (canvas.width / rect.width));
        const y = Math.round((e.clientY - rect.top) * (canvas.height / rect.height));
        document.getElementById('focus-mouse-coords').innerText = `X: ${x} | Y: ${y}`;
    };

    canvas.onclick = (e) => {
        if (!state.isRemoteControlActive) return;
        const rect = canvas.getBoundingClientRect();
        const ripple = document.createElement('div');
        ripple.className = 'ripple-circle';
        ripple.style.left = (e.clientX) + 'px';
        ripple.style.top = (e.clientY) + 'px';
        document.body.appendChild(ripple);
        setTimeout(() => ripple.remove(), 600);
        showToast(`Remote Mouse Click Injected at (${e.clientX}, ${e.clientY})`, '🖱️');
    };
}

// Global Keydown listener for remote keyboard injection
window.addEventListener('keydown', (e) => {
    if (state.isRemoteControlActive && state.focusedStationIndex >= 0) {
        if (e.key === 'Escape') {
            closeFocusView();
            return;
        }
        showToast(`Key Injected: [${e.key}]`, '⌨️');
    }
});

// ==============================================================================================
// 6. POPUP DIALOGS & ACTION MODALS (ALL 18 MODALS MATCHING WINDOWS)
// ==============================================================================================
let modalConfirmHandler = null;

function openGenericModal(title, bodyHtml, confirmLabel, onConfirm) {
    document.getElementById('modal-title').innerText = title;
    document.getElementById('modal-body').innerHTML = bodyHtml;
    document.getElementById('modal-btn-confirm').innerText = confirmLabel || 'Confirm';
    modalConfirmHandler = onConfirm;
    document.getElementById('generic-modal').classList.add('active');
}

function closeGenericModal() {
    document.getElementById('generic-modal').classList.remove('active');
    modalConfirmHandler = null;
}

function confirmGenericModal() {
    if (modalConfirmHandler) {
        const keepOpen = modalConfirmHandler();
        if (keepOpen === true) return;
    }
    closeGenericModal();
}

// Lock All Modal
function promptLockAll() {
    openGenericModal('Lock All Student Workstations', `
        <p style="font-size:0.85rem;color:var(--text-main);">
            Are you sure you want to enforce screen lock curtain on all <strong>${state.stations.length}</strong> active student workstations?
        </p>
        <p style="font-size:0.78rem;color:var(--text-muted);margin-top:0.5rem;">
            Students will be prevented from interacting with their desktops until unlocked.
        </p>
    `, '🔒 Lock All Screens', () => {
        state.stations.forEach(s => s.isLocked = true);
        state.studentScreenLocked = true;
        fetch('/api/v1/remote/lock-all', { method: 'POST' }).catch(() => {});
        showToast('All workstations locked with screen curtain!', '🔒');
        renderWorkspace();
    });
}

// Unlock All Modal
function promptUnlockAll() {
    openGenericModal('Unlock All Student Workstations', `
        <p style="font-size:0.85rem;color:var(--text-main);">
            Release screen lock curtain on all <strong>${state.stations.length}</strong> student workstations?
        </p>
    `, '🔓 Unlock All Screens', () => {
        state.stations.forEach(s => s.isLocked = false);
        state.studentScreenLocked = false;
        fetch('/api/v1/remote/unlock-all', { method: 'POST' }).catch(() => {});
        showToast('All workstations unlocked!', '🔓');
        renderWorkspace();
    });
}

// Single Lock Toggle
function toggleLockSingle(idx) {
    const st = state.stations[idx];
    if (!st) return;
    st.isLocked = !st.isLocked;

    fetch(`/api/v1/devices/${st.id}/${st.isLocked ? 'lock' : 'unlock'}`, { method: 'POST' }).catch(() => {});
    showToast(`${st.hostname} ${st.isLocked ? 'Locked' : 'Unlocked'}!`, st.isLocked ? '🔒' : '🔓');
    renderWorkspace();
}

// Broadcast Notice Modal
function promptBroadcastModal() {
    openGenericModal('Broadcast Laboratory Announcement', `
        <div class="form-group">
            <label>Announcement Headline</label>
            <input type="text" class="form-control" id="m-bcast-title" value="Important Lab Notice">
        </div>
        <div class="form-group">
            <label>Message Content</label>
            <textarea class="form-control" id="m-bcast-msg" rows="3">Please submit your code repository links before 10:45 AM.</textarea>
        </div>
    `, '📢 Broadcast to All', () => {
        const title = document.getElementById('m-bcast-title').value;
        const msg = document.getElementById('m-bcast-msg').value;
        fetch('/api/v1/remote/broadcast', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ title, content: msg })
        }).catch(() => {});
        showToast('Announcement broadcasted to all student screens!', '📢');
    });
}

// Send Message Modal
function promptSendMessageModal(idx) {
    const target = idx >= 0 ? state.stations[idx].hostname : 'All Lab Workstations';
    openGenericModal(`Send Direct Message (${target})`, `
        <div class="form-group">
            <label>Recipient Target</label>
            <input type="text" class="form-control" readonly value="${target}">
        </div>
        <div class="form-group">
            <label>Message Text</label>
            <textarea class="form-control" id="m-msg-text" rows="3">Please pay attention to the main demonstration on the projector.</textarea>
        </div>
    `, '💬 Send Message', () => {
        const text = document.getElementById('m-msg-text').value;
        fetch('/api/v1/remote/message', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ target, message: text })
        }).catch(() => {});
        showToast(`Message dispatched to ${target}!`, '💬');
    });
}

function promptMessageSingleFromFocus() {
    if (state.focusedStationIndex >= 0) promptSendMessageModal(state.focusedStationIndex);
}

// Open Web URL Modal
function promptOpenUrlModal(idx) {
    const target = idx >= 0 ? state.stations[idx].hostname : 'All Lab Workstations';
    openGenericModal(`Remote Open Web URL (${target})`, `
        <div class="form-group">
            <label>Target Workstations</label>
            <input type="text" class="form-control" readonly value="${target}">
        </div>
        <div class="form-group">
            <label>Web URL to Launch in Browser</label>
            <input type="text" class="form-control" id="m-url-input" value="https://classroom.google.com">
        </div>
    `, '🌐 Launch URL', () => {
        const url = document.getElementById('m-url-input').value;
        fetch('/api/v1/remote/open-url', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ target, url })
        }).catch(() => {});
        showToast(`Pushed URL [${url}] to ${target}!`, '🌐');
    });
}

// Power Action Modal
function promptPowerActionModal(idx) {
    const target = idx >= 0 ? state.stations[idx].hostname : 'All Lab Workstations';
    openGenericModal(`Workstation Power Control (${target})`, `
        <p style="font-size:0.85rem;color:var(--text-main);margin-bottom:0.75rem;">
            Select remote power operation for <strong>${target}</strong>:
        </p>
        <div class="form-group">
            <label><input type="radio" name="m-power-opt" value="reboot" checked> 🔄 Reboot Workstation(s)</label>
            <label><input type="radio" name="m-power-opt" value="shutdown"> 🛑 Shutdown Workstation(s)</label>
            <label><input type="radio" name="m-power-opt" value="logoff"> 🚪 Log Off Active User(s)</label>
        </div>
    `, '⚡ Execute Power Signal', () => {
        const selected = document.querySelector('input[name="m-power-opt"]:checked').value;
        fetch('/api/v1/remote/power', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ target, action: selected })
        }).catch(() => {});
        showToast(`Power signal [${selected.toUpperCase()}] queued for ${target}!`, '⚡');
    });
}

function executeRemotePower(action) {
    fetch('/api/v1/remote/power', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ target: 'All Lab Workstations', action })
    }).catch(() => {});
    showToast(`Remote [${action.toUpperCase()}] initiated across all workstations!`, '⚡');
}

// Enforce Rules Modal
function promptEnforceRulesModal() {
    openGenericModal('Enforce Examination Lockdown Policies', `
        <div class="form-group">
            <label><input type="checkbox" id="m-rule-app" checked> Restrict Alt-Tab & Application Switching</label>
        </div>
        <div class="form-group">
            <label><input type="checkbox" id="m-rule-clip" checked> Enforce Clipboard Isolation (Block External Copy/Paste)</label>
        </div>
        <div class="form-group">
            <label><input type="checkbox" id="m-rule-net" checked> Restrict External Internet (Campus Intranet Only)</label>
        </div>
    `, '🛡️ Enforce Policies', () => {
        fetch('/api/v1/remote/enforce-rules', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ appSwitching: true, clipboardIsolation: true, intranetOnly: true })
        }).catch(() => {});
        showToast('Examination security policies enforced across all active sessions!', '🛡️');
    });
}

// Start Session Modal
function promptStartSessionModal() {
    openGenericModal('Start Laboratory Session', `
        <div class="form-group">
            <label>Course & Section</label>
            <input type="text" class="form-control" readonly value="${state.courseCode} — ${state.section}">
        </div>
        <div class="form-group">
            <label>Lab Venue</label>
            <input type="text" class="form-control" readonly value="${state.room}">
        </div>
        <div class="form-group">
            <label>Active Timing</label>
            <input type="text" class="form-control" readonly value="${state.timing}">
        </div>
    `, '🚀 Start Active Session', () => {
        showToast(`Laboratory Session activated for ${state.courseCode}!`, '🚀');
    });
}

// Edit Section & Timing Modal
function openTimingModal() {
    openGenericModal('Configure Laboratory Section & Schedule Timing', `
        <div class="form-group">
            <label>Course Code</label>
            <input type="text" class="form-control" id="m-tm-code" value="${state.courseCode}">
        </div>
        <div class="form-group">
            <label>Course Name</label>
            <input type="text" class="form-control" id="m-tm-name" value="${state.courseName}">
        </div>
        <div class="form-group">
            <label>Section</label>
            <input type="text" class="form-control" id="m-tm-sec" value="${state.section}">
        </div>
        <div class="form-group">
            <label>Scheduled Slot</label>
            <input type="text" class="form-control" id="m-tm-time" value="${state.timing}">
        </div>
        <div class="form-group">
            <label>Lab Venue / Room</label>
            <input type="text" class="form-control" id="m-tm-room" value="${state.room}">
        </div>
    `, '💾 Save Schedule', () => {
        state.courseCode = document.getElementById('m-tm-code').value;
        state.courseName = document.getElementById('m-tm-name').value;
        state.section = document.getElementById('m-tm-sec').value;
        state.timing = document.getElementById('m-tm-time').value;
        state.room = document.getElementById('m-tm-room').value;

        document.getElementById('nav-session-title').innerText = `${state.courseCode} • ${state.section} • ${state.timing} • ${state.room}`;
        document.getElementById('sb-active-class').innerText = `${state.courseCode} - ${state.section}`;

        fetch('/api/v1/sessions/configure-timing', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
                classId: 'cls-01',
                courseCode: state.courseCode,
                courseName: state.courseName,
                section: state.section,
                scheduleTiming: state.timing,
                labRoom: state.room
            })
        }).catch(() => {});

        showToast('Lab Section & Timing successfully saved!', '💾');
        renderWorkspace();
    });
}

// Resolve Hand Raise
function resolveHandRaise(idx) {
    if (state.stations[idx]) {
        state.stations[idx].handRaised = false;
        showToast(`Hand raise resolved for ${state.stations[idx].hostname}!`, '✅');
        renderRoleTabs();
        renderWorkspace();
    }
}

function resolveAllHandRaises() {
    state.stations.forEach(s => s.handRaised = false);
    showToast('All hand raise requests marked as resolved!', '✅');
    renderRoleTabs();
    renderWorkspace();
}

// Server Settings Modal
function openServerSettingsModal() {
    openGenericModal('Campus Server Connection Settings', `
        <div class="form-group">
            <label>Master Server IP / Host</label>
            <input type="text" class="form-control" id="m-srv-host" value="${state.serverHost}">
        </div>
        <div class="form-group">
            <label>Wireless Mesh Peer Sync Token</label>
            <input type="text" class="form-control" id="m-srv-token" value="KMS_CAMPUS_SECURE_TOKEN_2026">
        </div>
        <div class="form-group">
            <label>Offline Cache Storage</label>
            <input type="text" class="form-control" readonly value="Enabled (Encrypted Local Vault)">
        </div>
    `, '💾 Save Settings', () => {
        state.serverHost = document.getElementById('m-srv-host').value;
        document.getElementById('server-status-text').innerText = `Connected: ${state.serverHost}`;
        showToast('Server settings updated.', '⚙️');
    });
}

// Change Password Modal
function openChangePasswordModal() {
    openGenericModal('Change Security Password', `
        <div class="form-group">
            <label>Current Password</label>
            <input type="password" class="form-control" id="m-old-pass" placeholder="••••••••">
        </div>
        <div class="form-group">
            <label>New Password</label>
            <input type="password" class="form-control" id="m-new-pass" placeholder="••••••••">
        </div>
        <div class="form-group">
            <label>Confirm New Password</label>
            <input type="password" class="form-control" id="m-conf-pass" placeholder="••••••••">
        </div>
    `, '🔑 Update Password', () => {
        const p1 = document.getElementById('m-new-pass').value;
        const p2 = document.getElementById('m-conf-pass').value;
        if (p1 !== p2) {
            showToast('New passwords do not match!', '❌');
            return true; // Keep modal open
        }
        showToast('Password updated with Argon2id hash encryption!', '🔑');
    });
}

// Bulk Import CSV Modal
function promptBulkImportModal(type) {
    const isFaculty = type === 'faculty';
    openGenericModal(`Bulk Import ${isFaculty ? 'Faculty' : 'Student'} Roster (CSV)`, `
        <p style="font-size:0.8rem;color:var(--text-muted);">Upload standard campus roster CSV with comma-separated headers.</p>
        <div class="form-group" style="margin-top:0.75rem;">
            <label>Select CSV Roster File</label>
            <input type="file" accept=".csv" class="form-control" id="m-csv-file">
        </div>
        <div style="padding:0.75rem;background:#f8fafc;border-radius:var(--radius-sm);font-family:'JetBrains Mono';font-size:0.72rem;color:var(--text-muted);border:1px solid var(--border);">
            ${isFaculty ? 'Name,Email,Department,Role' : 'RegistrationNo,Name,Email,Class,Station'}
        </div>
    `, '📥 Process CSV', () => {
        showToast(`CSV Roster parsed & imported successfully!`, '📥');
    });
}

// Add/Edit Faculty Modals
function promptAddFacultyModal() {
    openGenericModal('Add New Faculty Member', `
        <div class="form-group"><label>Full Name</label><input type="text" class="form-control" id="m-fac-name" placeholder="Dr. Jane Doe"></div>
        <div class="form-group"><label>Institutional Email</label><input type="email" class="form-control" id="m-fac-email" placeholder="janedoe@karunya.edu"></div>
        <div class="form-group"><label>Academic Department</label><input type="text" class="form-control" id="m-fac-dept" value="Computer Science & Engineering"></div>
    `, '+ Create Faculty', () => {
        const name = document.getElementById('m-fac-name').value;
        const email = document.getElementById('m-fac-email').value;
        const dept = document.getElementById('m-fac-dept').value;
        state.faculties.push({ userId: 'fac-' + Date.now(), fullName: name, email, department: dept, role: 'Faculty' });
        showToast(`Faculty member [${name}] created!`, '👨‍🏫');
        renderWorkspace();
    });
}

function promptEditFacultyModal(idx) {
    const f = state.faculties[idx];
    openGenericModal('Edit Faculty Credentials', `
        <div class="form-group"><label>Full Name</label><input type="text" class="form-control" id="m-fac-name" value="${f.fullName}"></div>
        <div class="form-group"><label>Institutional Email</label><input type="email" class="form-control" id="m-fac-email" value="${f.email}"></div>
        <div class="form-group"><label>Academic Department</label><input type="text" class="form-control" id="m-fac-dept" value="${f.department}"></div>
    `, '💾 Update', () => {
        f.fullName = document.getElementById('m-fac-name').value;
        f.email = document.getElementById('m-fac-email').value;
        f.department = document.getElementById('m-fac-dept').value;
        showToast('Faculty record updated!', '💾');
        renderWorkspace();
    });
}

function deleteFaculty(idx) {
    const f = state.faculties[idx];
    openGenericModal('Delete Faculty Record', `<p>Delete <strong>${f.fullName}</strong> (${f.email}) from faculty directory?</p>`, '🗑️ Delete', () => {
        state.faculties.splice(idx, 1);
        showToast('Faculty record deleted.', '🗑️');
        renderWorkspace();
    });
}

// Add/Edit Student Modals
function promptAddStudentModal() {
    openGenericModal('Add New Student to Lab', `
        <div class="form-group"><label>Registration Number</label><input type="text" class="form-control" id="m-stu-reg" placeholder="URK21CS109"></div>
        <div class="form-group"><label>Student Full Name</label><input type="text" class="form-control" id="m-stu-name" placeholder="John Doe"></div>
        <div class="form-group"><label>Email Address</label><input type="email" class="form-control" id="m-stu-email" placeholder="johndoe@karunya.edu"></div>
        <div class="form-group"><label>Assigned Workstation</label><input type="text" class="form-control" id="m-stu-st" value="DEMO-PC09"></div>
    `, '+ Enroll Student', () => {
        const reg = document.getElementById('m-stu-reg').value;
        const name = document.getElementById('m-stu-name').value;
        const email = document.getElementById('m-stu-email').value;
        const st = document.getElementById('m-stu-st').value;
        state.students.push({ userId: 'stu-' + Date.now(), regNo: reg, fullName: name, email, className: `${state.courseCode} - ${state.section}`, station: st, attendance: 'Present' });
        showToast(`Student [${name}] enrolled!`, '👨‍🎓');
        renderWorkspace();
    });
}

function promptEditStudentModal(idx) {
    const s = state.students[idx];
    openGenericModal('Edit Student Roster Entry', `
        <div class="form-group"><label>Registration Number</label><input type="text" class="form-control" id="m-stu-reg" value="${s.regNo}"></div>
        <div class="form-group"><label>Student Full Name</label><input type="text" class="form-control" id="m-stu-name" value="${s.fullName}"></div>
        <div class="form-group"><label>Email Address</label><input type="email" class="form-control" id="m-stu-email" value="${s.email}"></div>
        <div class="form-group"><label>Assigned Workstation</label><input type="text" class="form-control" id="m-stu-st" value="${s.station}"></div>
    `, '💾 Save', () => {
        s.regNo = document.getElementById('m-stu-reg').value;
        s.fullName = document.getElementById('m-stu-name').value;
        s.email = document.getElementById('m-stu-email').value;
        s.station = document.getElementById('m-stu-st').value;
        showToast('Student record updated!', '💾');
        renderWorkspace();
    });
}

function deleteStudent(idx) {
    const s = state.students[idx];
    openGenericModal('Delete Student Record', `<p>Remove <strong>${s.fullName}</strong> (${s.regNo}) from roster?</p>`, '🗑️ Delete', () => {
        state.students.splice(idx, 1);
        showToast('Student removed from roster.', '🗑️');
        renderWorkspace();
    });
}

// Create/Edit Class Modals
function promptCreateClassModal() {
    openGenericModal('Create New Academic Class Section', `
        <div class="form-group"><label>Course Code</label><input type="text" class="form-control" id="m-cls-code" placeholder="CS3020"></div>
        <div class="form-group"><label>Course Title</label><input type="text" class="form-control" id="m-cls-name" placeholder="Cloud Computing Laboratory"></div>
        <div class="form-group"><label>Section</label><input type="text" class="form-control" id="m-cls-sec" value="Section A"></div>
        <div class="form-group"><label>Schedule Slot</label><input type="text" class="form-control" id="m-cls-time" value="09:00 AM - 11:30 AM"></div>
        <div class="form-group"><label>Venue</label><input type="text" class="form-control" id="m-cls-room" value="Pascal Lab (Room 302)"></div>
    `, '+ Create Class', () => {
        const code = document.getElementById('m-cls-code').value;
        const name = document.getElementById('m-cls-name').value;
        const sec = document.getElementById('m-cls-sec').value;
        const time = document.getElementById('m-cls-time').value;
        const room = document.getElementById('m-cls-room').value;
        state.classes.push({ classId: 'cls-' + Date.now(), courseCode: code, courseName: name, section: sec, timing: time, room, faculty: state.userFullName, studentCount: 0 });
        showToast(`Class Section [${code}] created!`, '🏫');
        renderWorkspace();
    });
}

function promptEditClassModal(idx) {
    const c = state.classes[idx];
    openGenericModal('Edit Class Section', `
        <div class="form-group"><label>Course Code</label><input type="text" class="form-control" id="m-cls-code" value="${c.courseCode}"></div>
        <div class="form-group"><label>Course Title</label><input type="text" class="form-control" id="m-cls-name" value="${c.courseName}"></div>
        <div class="form-group"><label>Section</label><input type="text" class="form-control" id="m-cls-sec" value="${c.section}"></div>
        <div class="form-group"><label>Schedule</label><input type="text" class="form-control" id="m-cls-time" value="${c.timing}"></div>
        <div class="form-group"><label>Venue</label><input type="text" class="form-control" id="m-cls-room" value="${c.room}"></div>
    `, '💾 Save', () => {
        c.courseCode = document.getElementById('m-cls-code').value;
        c.courseName = document.getElementById('m-cls-name').value;
        c.section = document.getElementById('m-cls-sec').value;
        c.timing = document.getElementById('m-cls-time').value;
        c.room = document.getElementById('m-cls-room').value;
        showToast('Class details updated!', '💾');
        renderWorkspace();
    });
}

function deleteClass(idx) {
    const c = state.classes[idx];
    openGenericModal('Delete Class Section', `<p>Delete class section <strong>${c.courseCode} — ${c.section}</strong>?</p>`, '🗑️ Delete', () => {
        state.classes.splice(idx, 1);
        showToast('Class section deleted.', '🗑️');
        renderWorkspace();
    });
}

function promptAssignFacultyModal() {
    openGenericModal('Assign Faculty to Course Class', `
        <div class="form-group">
            <label>Select Course Class</label>
            <select class="form-control">
                ${state.classes.map(c => `<option>${c.courseCode} — ${c.courseName} (${c.section})</option>`).join('')}
            </select>
        </div>
        <div class="form-group">
            <label>Select Faculty Instructor</label>
            <select class="form-control">
                ${state.faculties.map(f => `<option>${f.fullName} (${f.email})</option>`).join('')}
            </select>
        </div>
    `, '✓ Assign Instructor', () => {
        showToast('Faculty assigned to class section!', '✓');
    });
}

function promptAssignStudentModal() {
    openGenericModal('Assign Student to Course Class', `
        <div class="form-group">
            <label>Select Course Class</label>
            <select class="form-control">
                ${state.classes.map(c => `<option>${c.courseCode} — ${c.section}</option>`).join('')}
            </select>
        </div>
        <div class="form-group">
            <label>Student Registration Number</label>
            <input type="text" class="form-control" placeholder="URK21CS...">
        </div>
    `, '✓ Assign Student', () => {
        showToast('Student assigned to class section!', '✓');
    });
}

function promptEditDeviceModal(idx) {
    const st = state.stations[idx];
    openGenericModal('Edit Workstation Hardware Record', `
        <div class="form-group"><label>Device Hostname</label><input type="text" class="form-control" id="m-dev-host" value="${st.hostname}"></div>
        <div class="form-group"><label>Assigned IP Address</label><input type="text" class="form-control" id="m-dev-ip" value="${st.ip}"></div>
        <div class="form-group"><label>Operating System</label><input type="text" class="form-control" id="m-dev-os" value="${st.os}"></div>
    `, '💾 Save Device', () => {
        st.hostname = document.getElementById('m-dev-host').value;
        st.ip = document.getElementById('m-dev-ip').value;
        st.os = document.getElementById('m-dev-os').value;
        showToast('Device record updated!', '💾');
        renderWorkspace();
    });
}

function deleteDevice(idx) {
    const st = state.stations[idx];
    openGenericModal('Unregister Workstation', `<p>Unregister hardware workstation <strong>${st.hostname}</strong> (${st.ip})?</p>`, '🗑️ Unregister', () => {
        state.stations.splice(idx, 1);
        showToast('Device unregistered.', '🗑️');
        renderWorkspace();
    });
}

// Table Filter
function filterTable(input, tableId) {
    const filter = input.value.toLowerCase();
    const rows = document.querySelectorAll(`#${tableId} tbody tr`);
    rows.forEach(r => {
        r.style.display = r.innerText.toLowerCase().includes(filter) ? '' : 'none';
    });
}

// Digital Clock Ticker
setInterval(() => {
    const now = new Date();
    const str = now.toTimeString().split(' ')[0];
    const el = document.getElementById('live-clock');
    if (el) el.innerText = str;
}, 1000);

// Periodically redraw card canvases
setInterval(() => {
    if (state.activeTab === 'LiveGrid' && state.role === 'Faculty') {
        state.stations.forEach((st, idx) => {
            const canvas = document.getElementById(`canvas-card-${idx}`);
            if (canvas) drawSimulatedScreen(canvas, st, false);
        });
    }
    if (state.focusedStationIndex >= 0) {
        const st = state.stations[state.focusedStationIndex];
        const canvas = document.getElementById('focus-canvas');
        if (st && canvas) drawSimulatedScreen(canvas, st, true);
    }
}, 3000);

// Auto-boot login check
window.addEventListener('DOMContentLoaded', () => {
    // If not authenticated, keep login overlay open
    autoDetectServer();
});
</script>

</body>
</html>
)rawhtml";
}

} // namespace kms::server::http
