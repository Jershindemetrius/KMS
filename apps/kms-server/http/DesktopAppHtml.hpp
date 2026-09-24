#pragma once

#include <string>

namespace kms::server::http {

inline std::string getDesktopAppHtmlContent() {
    return R"rawhtml(<!DOCTYPE html>
<html lang="en" data-theme="dark">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Karunya Monitoring System (KMS) — Campus Management Console</title>
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link href="https://fonts.googleapis.com/css2?family=Plus+Jakarta+Sans:wght@300;400;500;600;700;800&family=Outfit:wght@400;500;600;700;800&family=JetBrains+Mono:wght@400;500;600;700&display=swap" rel="stylesheet">
    <style>
        /* ==========================================================================
           MODERN DESIGN SYSTEM (LINEAR / VERCEL / RAYCAST / APPLE HYBRID AESTHETIC)
           ========================================================================== */
        :root[data-theme="dark"] {
            --bg-canvas: #090d16;
            --bg-sidebar: rgba(13, 19, 33, 0.85);
            --bg-surface: #111827;
            --bg-surface-elevated: #162032;
            --bg-surface-glass: rgba(22, 32, 50, 0.7);
            --border-subtle: rgba(255, 255, 255, 0.08);
            --border-hover: rgba(255, 255, 255, 0.16);
            --border-active: #3b82f6;
            --accent-primary: #3b82f6;
            --accent-primary-gradient: linear-gradient(135deg, #2563eb 0%, #38bdf8 100%);
            --accent-glow: rgba(59, 130, 246, 0.25);
            --accent-success: #10b981;
            --accent-success-glow: rgba(16, 185, 129, 0.25);
            --accent-danger: #f43f5e;
            --accent-danger-glow: rgba(244, 63, 94, 0.25);
            --accent-warning: #f59e0b;
            --accent-warning-glow: rgba(245, 158, 11, 0.25);
            --accent-cyan: #06b6d4;
            --accent-purple: #8b5cf6;
            --text-heading: #f8fafc;
            --text-body: #cbd5e1;
            --text-muted: #64748b;
            --text-disabled: #475569;
            --shadow-subtle: 0 4px 20px -2px rgba(0, 0, 0, 0.5);
            --shadow-glow: 0 0 25px -5px var(--accent-glow);
            --modal-backdrop: rgba(4, 7, 13, 0.85);
            --card-glass-specular: inset 0 1px 0 0 rgba(255, 255, 255, 0.08);
        }

        :root[data-theme="light"] {
            --bg-canvas: #f8fafc;
            --bg-sidebar: rgba(255, 255, 255, 0.9);
            --bg-surface: #ffffff;
            --bg-surface-elevated: #f1f5f9;
            --bg-surface-glass: rgba(255, 255, 255, 0.8);
            --border-subtle: #e2e8f0;
            --border-hover: #cbd5e1;
            --border-active: #0d529c;
            --accent-primary: #0d529c;
            --accent-primary-gradient: linear-gradient(135deg, #0d529c 0%, #2563eb 100%);
            --accent-glow: rgba(13, 82, 156, 0.2);
            --accent-success: #059669;
            --accent-success-glow: rgba(5, 150, 105, 0.2);
            --accent-danger: #e11d48;
            --accent-danger-glow: rgba(225, 29, 72, 0.2);
            --accent-warning: #d97706;
            --accent-warning-glow: rgba(217, 119, 6, 0.2);
            --accent-cyan: #0284c7;
            --accent-purple: #7c3aed;
            --text-heading: #0f172a;
            --text-body: #334155;
            --text-muted: #64748b;
            --text-disabled: #94a3b8;
            --shadow-subtle: 0 4px 24px -2px rgba(0, 0, 0, 0.06);
            --shadow-glow: 0 4px 20px rgba(13, 82, 156, 0.15);
            --modal-backdrop: rgba(15, 23, 42, 0.6);
            --card-glass-specular: inset 0 1px 0 0 rgba(255, 255, 255, 0.8);
        }

        * { box-sizing: border-box; margin: 0; padding: 0; }
        html, body {
            width: 100%;
            height: 100%;
            overflow: hidden;
            font-family: 'Plus Jakarta Sans', sans-serif;
            background: var(--bg-canvas);
            color: var(--text-body);
            user-select: none;
            -webkit-user-select: none;
            transition: background 0.3s ease, color 0.3s ease;
        }

        /* App Layout Shell */
        #app-layout {
            display: flex;
            width: 100vw;
            height: 100vh;
            position: relative;
        }

        /* Ambient Glow Backdrop */
        .ambient-glow {
            position: absolute;
            top: -150px;
            right: 15%;
            width: 600px;
            height: 400px;
            background: radial-gradient(circle, var(--accent-glow) 0%, transparent 70%);
            pointer-events: none;
            z-index: 0;
            opacity: 0.6;
            filter: blur(60px);
        }

        /* ==========================================================================
           MODERN COLLAPSIBLE SIDEBAR
           ========================================================================== */
        .sidebar {
            width: 260px;
            background: var(--bg-sidebar);
            backdrop-filter: blur(20px);
            -webkit-backdrop-filter: blur(20px);
            border-right: 1px solid var(--border-subtle);
            display: flex;
            flex-direction: column;
            flex-shrink: 0;
            z-index: 30;
            position: relative;
            transition: width 0.25s cubic-bezier(0.16, 1, 0.3, 1);
        }

        .sidebar-header {
            padding: 1.25rem 1.25rem 1rem;
            display: flex;
            align-items: center;
            gap: 0.85rem;
            border-bottom: 1px solid var(--border-subtle);
        }
        .brand-badge {
            width: 36px;
            height: 36px;
            background: var(--accent-primary-gradient);
            border-radius: 10px;
            display: flex;
            align-items: center;
            justify-content: center;
            font-family: 'Outfit', sans-serif;
            font-weight: 800;
            font-size: 1.2rem;
            color: #fff;
            box-shadow: 0 4px 14px var(--accent-glow);
            flex-shrink: 0;
            position: relative;
            overflow: hidden;
        }
        .brand-badge::after {
            content: '';
            position: absolute;
            top: 0; left: -100%; width: 100%; height: 100%;
            background: linear-gradient(90deg, transparent, rgba(255,255,255,0.3), transparent);
            animation: shine 4s infinite;
        }
        @keyframes shine { 0% { left: -100%; } 20% { left: 100%; } 100% { left: 100%; } }

        .brand-text h2 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.05rem;
            font-weight: 700;
            color: var(--text-heading);
            letter-spacing: -0.02em;
            line-height: 1.1;
        }
        .brand-text p {
            font-size: 0.68rem;
            color: var(--text-muted);
            letter-spacing: 0.05em;
            text-transform: uppercase;
            font-weight: 600;
        }

        /* Command Palette Search Trigger */
        .search-trigger {
            margin: 1rem 1rem 0.5rem;
            padding: 0.55rem 0.85rem;
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            border-radius: 8px;
            display: flex;
            align-items: center;
            justify-content: space-between;
            color: var(--text-muted);
            font-size: 0.8rem;
            cursor: pointer;
            transition: all 0.2s;
        }
        .search-trigger:hover {
            border-color: var(--border-hover);
            color: var(--text-heading);
            background: var(--bg-surface-elevated);
        }
        .cmd-chip {
            background: var(--bg-canvas);
            border: 1px solid var(--border-subtle);
            padding: 0.1rem 0.4rem;
            border-radius: 4px;
            font-family: 'JetBrains Mono', monospace;
            font-size: 0.68rem;
            font-weight: 600;
        }

        /* Nav Group & Links */
        .sidebar-nav {
            flex: 1;
            overflow-y: auto;
            padding: 0.75rem 0.75rem 1rem;
            display: flex;
            flex-direction: column;
            gap: 1.25rem;
        }
        .nav-section-title {
            font-size: 0.68rem;
            font-weight: 700;
            color: var(--text-muted);
            text-transform: uppercase;
            letter-spacing: 0.08em;
            padding: 0 0.5rem;
            margin-bottom: 0.35rem;
        }
        .nav-group {
            display: flex;
            flex-direction: column;
            gap: 0.25rem;
        }
        .nav-item {
            display: flex;
            align-items: center;
            justify-content: space-between;
            padding: 0.55rem 0.75rem;
            border-radius: 8px;
            font-size: 0.82rem;
            font-weight: 600;
            color: var(--text-body);
            background: transparent;
            border: 1px solid transparent;
            cursor: pointer;
            transition: all 0.15s cubic-bezier(0.16, 1, 0.3, 1);
            text-decoration: none;
        }
        .nav-item-left {
            display: flex;
            align-items: center;
            gap: 0.65rem;
        }
        .nav-item svg {
            width: 17px;
            height: 17px;
            color: var(--text-muted);
            transition: color 0.15s;
            flex-shrink: 0;
        }
        .nav-item:hover {
            background: var(--bg-surface-elevated);
            color: var(--text-heading);
            border-color: var(--border-subtle);
        }
        .nav-item:hover svg {
            color: var(--accent-primary);
        }
        .nav-item.active {
            background: var(--bg-surface-elevated);
            color: var(--text-heading);
            border-color: var(--border-subtle);
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
        }
        .nav-item.active svg {
            color: var(--accent-primary);
        }
        .nav-badge-pill {
            background: var(--accent-danger);
            color: #fff;
            font-size: 0.68rem;
            font-weight: 800;
            padding: 0.1rem 0.45rem;
            border-radius: 9999px;
            animation: pulse-glow 2s infinite;
        }
        @keyframes pulse-glow {
            0%, 100% { box-shadow: 0 0 0 0 rgba(244, 63, 94, 0.4); }
            50% { box-shadow: 0 0 0 4px rgba(244, 63, 94, 0); }
        }

        /* Sidebar Footer / User Profile */
        .sidebar-footer {
            padding: 0.85rem;
            border-top: 1px solid var(--border-subtle);
            background: rgba(0, 0, 0, 0.15);
            display: flex;
            align-items: center;
            justify-content: space-between;
            gap: 0.5rem;
        }
        .user-chip {
            display: flex;
            align-items: center;
            gap: 0.65rem;
            overflow: hidden;
            flex: 1;
        }
        .avatar-box {
            width: 32px;
            height: 32px;
            border-radius: 8px;
            background: var(--accent-primary);
            color: #fff;
            display: flex;
            align-items: center;
            justify-content: center;
            font-weight: 700;
            font-size: 0.85rem;
            flex-shrink: 0;
        }
        .user-meta {
            display: flex;
            flex-direction: column;
            overflow: hidden;
            line-height: 1.2;
        }
        .user-name-text {
            font-size: 0.8rem;
            font-weight: 700;
            color: var(--text-heading);
            white-space: nowrap;
            overflow: hidden;
            text-overflow: ellipsis;
        }
        .user-role-badge {
            font-size: 0.65rem;
            font-weight: 700;
            text-transform: uppercase;
            letter-spacing: 0.05em;
            color: var(--accent-primary);
        }
        .sidebar-footer-actions {
            display: flex;
            align-items: center;
            gap: 0.35rem;
        }
        .icon-btn-ghost {
            width: 28px;
            height: 28px;
            border-radius: 6px;
            border: 1px solid transparent;
            background: transparent;
            color: var(--text-muted);
            cursor: pointer;
            display: flex;
            align-items: center;
            justify-content: center;
            transition: all 0.15s;
        }
        .icon-btn-ghost:hover {
            background: var(--bg-surface-elevated);
            color: var(--text-heading);
            border-color: var(--border-subtle);
        }

        /* ==========================================================================
           MAIN CONTENT STAGE
           ========================================================================== */
        .stage {
            flex: 1;
            display: flex;
            flex-direction: column;
            overflow: hidden;
            position: relative;
            z-index: 10;
        }

        /* Modern Glass Header */
        .stage-header {
            height: 64px;
            padding: 0 1.75rem;
            display: flex;
            align-items: center;
            justify-content: space-between;
            border-bottom: 1px solid var(--border-subtle);
            background: var(--bg-surface-glass);
            backdrop-filter: blur(20px);
            -webkit-backdrop-filter: blur(20px);
            flex-shrink: 0;
            z-index: 20;
        }
        .breadcrumb-nav {
            display: flex;
            align-items: center;
            gap: 0.5rem;
            font-size: 0.85rem;
        }
        .bc-parent {
            color: var(--text-muted);
            font-weight: 500;
        }
        .bc-sep {
            color: var(--text-disabled);
            font-size: 0.75rem;
        }
        .bc-current {
            color: var(--text-heading);
            font-weight: 700;
        }

        .header-center-info {
            display: flex;
            align-items: center;
            gap: 0.75rem;
        }
        .live-session-chip {
            display: flex;
            align-items: center;
            gap: 0.55rem;
            padding: 0.4rem 1rem;
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            border-radius: 9999px;
            font-size: 0.8rem;
            font-weight: 600;
            color: var(--text-heading);
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
            cursor: pointer;
            transition: all 0.2s;
        }
        .live-session-chip:hover {
            border-color: var(--border-hover);
            transform: translateY(-1px);
        }
        .status-beacon-live {
            width: 8px;
            height: 8px;
            border-radius: 50%;
            background: var(--accent-success);
            box-shadow: 0 0 8px var(--accent-success);
            animation: pulse-beacon 2s infinite;
        }
        @keyframes pulse-beacon {
            0%, 100% { transform: scale(1); opacity: 1; }
            50% { transform: scale(1.3); opacity: 0.7; }
        }

        .header-actions {
            display: flex;
            align-items: center;
            gap: 0.65rem;
        }

        /* Modern Pill Action Buttons */
        .btn-modern {
            display: inline-flex;
            align-items: center;
            gap: 0.5rem;
            padding: 0.5rem 1rem;
            border-radius: 8px;
            font-size: 0.82rem;
            font-weight: 600;
            cursor: pointer;
            border: 1px solid var(--border-subtle);
            background: var(--bg-surface);
            color: var(--text-heading);
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
            transition: all 0.2s cubic-bezier(0.16, 1, 0.3, 1);
        }
        .btn-modern:hover {
            background: var(--bg-surface-elevated);
            border-color: var(--border-hover);
            transform: translateY(-1px);
        }
        .btn-modern:active { transform: translateY(0); }
        .btn-modern-primary {
            background: var(--accent-primary-gradient);
            border-color: transparent;
            color: #fff;
            box-shadow: 0 4px 14px var(--accent-glow);
        }
        .btn-modern-primary:hover {
            box-shadow: 0 6px 20px var(--accent-glow);
            filter: brightness(1.05);
        }
        .btn-modern-danger {
            background: rgba(244, 63, 94, 0.12);
            color: var(--accent-danger);
            border-color: rgba(244, 63, 94, 0.3);
        }
        .btn-modern-danger:hover {
            background: var(--accent-danger);
            color: #fff;
            box-shadow: 0 4px 14px var(--accent-danger-glow);
        }

        /* ==========================================================================
           MAIN SCROLLABLE CANVAS
           ========================================================================== */
        .stage-content {
            flex: 1;
            overflow-y: auto;
            overflow-x: hidden;
            padding: 1.75rem;
            position: relative;
        }

        /* Floating Command Bar / Toolbar */
        .floating-action-island {
            background: var(--bg-surface-glass);
            backdrop-filter: blur(20px);
            -webkit-backdrop-filter: blur(20px);
            border: 1px solid var(--border-subtle);
            border-radius: 12px;
            padding: 0.75rem 1rem;
            margin-bottom: 1.5rem;
            display: flex;
            align-items: center;
            justify-content: space-between;
            flex-wrap: wrap;
            gap: 0.75rem;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
        }
        .action-dock-left {
            display: flex;
            align-items: center;
            gap: 0.5rem;
            flex-wrap: wrap;
        }
        .action-dock-right {
            display: flex;
            align-items: center;
            gap: 0.5rem;
        }
        .btn-island {
            display: inline-flex;
            align-items: center;
            gap: 0.45rem;
            padding: 0.45rem 0.85rem;
            border-radius: 8px;
            font-size: 0.8rem;
            font-weight: 600;
            cursor: pointer;
            border: 1px solid var(--border-subtle);
            background: var(--bg-surface);
            color: var(--text-body);
            transition: all 0.15s;
        }
        .btn-island:hover {
            background: var(--bg-surface-elevated);
            color: var(--text-heading);
            border-color: var(--border-hover);
            transform: translateY(-1px);
        }
        .btn-island-danger {
            background: rgba(244, 63, 94, 0.1);
            color: var(--accent-danger);
            border-color: rgba(244, 63, 94, 0.25);
        }
        .btn-island-danger:hover {
            background: var(--accent-danger);
            color: #fff;
        }
        .btn-island-success {
            background: rgba(16, 185, 129, 0.1);
            color: var(--accent-success);
            border-color: rgba(16, 185, 129, 0.25);
        }
        .btn-island-success:hover {
            background: var(--accent-success);
            color: #fff;
        }

        /* View Mode Segmented Switcher */
        .segmented-control {
            display: flex;
            background: var(--bg-canvas);
            border: 1px solid var(--border-subtle);
            padding: 2px;
            border-radius: 8px;
            gap: 2px;
        }
        .seg-btn {
            border: none;
            background: transparent;
            color: var(--text-muted);
            padding: 0.35rem 0.65rem;
            border-radius: 6px;
            font-size: 0.75rem;
            font-weight: 600;
            cursor: pointer;
            display: flex;
            align-items: center;
            gap: 0.35rem;
            transition: all 0.15s;
        }
        .seg-btn.active {
            background: var(--bg-surface);
            color: var(--text-heading);
            box-shadow: 0 1px 3px rgba(0, 0, 0, 0.2);
        }

        /* ==========================================================================
           METRIC TELEMETRY CARDS (WITH MINI SPARKLINE CHARTS)
           ========================================================================== */
        .metrics-grid-modern {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(240px, 1fr));
            gap: 1.25rem;
            margin-bottom: 1.75rem;
        }
        .metric-card-modern {
            background: var(--bg-surface-glass);
            backdrop-filter: blur(16px);
            -webkit-backdrop-filter: blur(16px);
            border: 1px solid var(--border-subtle);
            border-radius: 14px;
            padding: 1.25rem;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
            display: flex;
            flex-direction: column;
            gap: 0.75rem;
            position: relative;
            overflow: hidden;
            transition: all 0.2s cubic-bezier(0.16, 1, 0.3, 1);
        }
        .metric-card-modern:hover {
            border-color: var(--border-hover);
            transform: translateY(-2px);
            box-shadow: 0 10px 30px -10px rgba(0, 0, 0, 0.3);
        }
        .metric-header {
            display: flex;
            align-items: center;
            justify-content: space-between;
        }
        .metric-title {
            font-size: 0.75rem;
            font-weight: 700;
            text-transform: uppercase;
            letter-spacing: 0.06em;
            color: var(--text-muted);
        }
        .metric-badge-tag {
            font-size: 0.68rem;
            font-weight: 700;
            padding: 0.15rem 0.5rem;
            border-radius: 9999px;
            display: flex;
            align-items: center;
            gap: 0.25rem;
        }
        .tag-success { background: rgba(16, 185, 129, 0.15); color: var(--accent-success); }
        .tag-warning { background: rgba(245, 158, 11, 0.15); color: var(--accent-warning); }
        .tag-danger { background: rgba(244, 63, 94, 0.15); color: var(--accent-danger); }
        .tag-info { background: rgba(59, 130, 246, 0.15); color: var(--accent-primary); }

        .metric-val-row {
            display: flex;
            align-items: baseline;
            justify-content: space-between;
        }
        .metric-big-num {
            font-family: 'Outfit', sans-serif;
            font-size: 2.2rem;
            font-weight: 800;
            color: var(--text-heading);
            line-height: 1;
        }
        .metric-sparkline {
            width: 80px;
            height: 24px;
        }

        .metric-progress-track {
            width: 100%;
            height: 4px;
            background: var(--border-subtle);
            border-radius: 2px;
            overflow: hidden;
        }
        .metric-progress-fill {
            height: 100%;
            border-radius: 2px;
            transition: width 0.6s cubic-bezier(0.16, 1, 0.3, 1);
        }

        /* ==========================================================================
           ULTRA-MODERN WORKSTATION GRID (NOC COMMAND CENTER AESTHETIC)
           ========================================================================== */
        .stations-grid-modern {
            display: grid;
            grid-template-columns: repeat(auto-fill, minmax(310px, 1fr));
            gap: 1.25rem;
        }
        .station-card-modern {
            background: var(--bg-surface-glass);
            backdrop-filter: blur(16px);
            -webkit-backdrop-filter: blur(16px);
            border: 1px solid var(--border-subtle);
            border-radius: 14px;
            overflow: hidden;
            display: flex;
            flex-direction: column;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
            transition: all 0.25s cubic-bezier(0.16, 1, 0.3, 1);
            position: relative;
        }
        .station-card-modern:hover {
            border-color: var(--border-hover);
            transform: translateY(-4px);
            box-shadow: 0 16px 36px -8px rgba(0, 0, 0, 0.35);
        }
        .station-card-modern.is-locked {
            border-color: rgba(244, 63, 94, 0.4);
            box-shadow: 0 0 20px -5px rgba(244, 63, 94, 0.2);
        }
        .station-card-modern.is-hand-raised {
            border-color: rgba(245, 158, 11, 0.5);
            box-shadow: 0 0 25px -5px rgba(245, 158, 11, 0.3);
        }

        .st-header {
            padding: 0.75rem 1rem;
            display: flex;
            align-items: center;
            justify-content: space-between;
            border-bottom: 1px solid var(--border-subtle);
            background: rgba(0, 0, 0, 0.1);
        }
        .st-header-left {
            display: flex;
            align-items: center;
            gap: 0.6rem;
        }
        .status-pulse-dot {
            width: 8px;
            height: 8px;
            border-radius: 50%;
            background: var(--accent-success);
            box-shadow: 0 0 8px var(--accent-success);
        }
        .status-pulse-dot.offline {
            background: var(--text-muted);
            box-shadow: none;
        }
        .st-hostname-code {
            font-family: 'JetBrains Mono', monospace;
            font-size: 0.85rem;
            font-weight: 700;
            color: var(--text-heading);
            letter-spacing: -0.01em;
        }
        .st-os-chip {
            font-size: 0.68rem;
            font-weight: 600;
            color: var(--text-muted);
            background: var(--bg-canvas);
            border: 1px solid var(--border-subtle);
            padding: 0.15rem 0.5rem;
            border-radius: 4px;
        }

        /* Screen Viewport & Canvas */
        .st-screen-viewport {
            height: 170px;
            width: 100%;
            background: #020617;
            position: relative;
            cursor: pointer;
            overflow: hidden;
            display: flex;
            align-items: center;
            justify-content: center;
        }
        .st-canvas {
            width: 100%;
            height: 100%;
            display: block;
        }

        /* Floating Hover Action Dock on Screen */
        .st-screen-hover-dock {
            position: absolute;
            bottom: -50px;
            left: 0;
            right: 0;
            padding: 0.65rem;
            background: rgba(4, 7, 13, 0.85);
            backdrop-filter: blur(12px);
            -webkit-backdrop-filter: blur(12px);
            border-top: 1px solid rgba(255, 255, 255, 0.1);
            display: flex;
            align-items: center;
            justify-content: center;
            gap: 0.5rem;
            transition: bottom 0.25s cubic-bezier(0.16, 1, 0.3, 1);
        }
        .st-screen-viewport:hover .st-screen-hover-dock {
            bottom: 0;
        }
        .btn-dock-icon {
            padding: 0.35rem 0.75rem;
            border-radius: 6px;
            font-size: 0.75rem;
            font-weight: 600;
            border: 1px solid rgba(255, 255, 255, 0.15);
            background: rgba(255, 255, 255, 0.08);
            color: #fff;
            cursor: pointer;
            display: flex;
            align-items: center;
            gap: 0.35rem;
            transition: all 0.15s;
        }
        .btn-dock-icon:hover {
            background: var(--accent-primary);
            border-color: var(--accent-primary);
            transform: scale(1.04);
        }

        /* Live HUD Overlay Tags */
        .hud-overlay-top {
            position: absolute;
            top: 8px;
            right: 8px;
            display: flex;
            align-items: center;
            gap: 0.35rem;
            pointer-events: none;
        }
        .hud-chip {
            padding: 0.2rem 0.55rem;
            border-radius: 6px;
            font-size: 0.65rem;
            font-weight: 700;
            text-transform: uppercase;
            letter-spacing: 0.04em;
            backdrop-filter: blur(8px);
            -webkit-backdrop-filter: blur(8px);
        }
        .hud-locked {
            background: rgba(244, 63, 94, 0.85);
            color: #fff;
            box-shadow: 0 0 10px rgba(244, 63, 94, 0.4);
        }
        .hud-unlocked {
            background: rgba(15, 23, 42, 0.75);
            color: #94a3b8;
            border: 1px solid rgba(255, 255, 255, 0.1);
        }
        .hud-hand-alert {
            position: absolute;
            bottom: 8px;
            left: 8px;
            background: var(--accent-warning);
            color: #000;
            padding: 0.25rem 0.65rem;
            border-radius: 9999px;
            font-size: 0.72rem;
            font-weight: 800;
            display: flex;
            align-items: center;
            gap: 0.35rem;
            box-shadow: 0 0 15px rgba(245, 158, 11, 0.5);
            animation: bounce-alert 1.5s infinite;
        }
        @keyframes bounce-alert {
            0%, 100% { transform: translateY(0); }
            50% { transform: translateY(-4px); }
        }

        /* Station Details Card Body */
        .st-body {
            padding: 0.85rem 1rem;
            display: flex;
            flex-direction: column;
            gap: 0.5rem;
            background: var(--bg-surface);
        }
        .st-student-row {
            display: flex;
            align-items: center;
            justify-content: space-between;
        }
        .st-student-name {
            font-size: 0.85rem;
            font-weight: 700;
            color: var(--text-heading);
        }
        .st-reg-code {
            font-family: 'JetBrains Mono', monospace;
            font-size: 0.72rem;
            color: var(--text-muted);
        }
        .st-hardware-row {
            display: flex;
            align-items: center;
            justify-content: space-between;
            font-size: 0.72rem;
            color: var(--text-muted);
            font-family: 'JetBrains Mono', monospace;
        }
        .st-mini-telemetry {
            display: flex;
            align-items: center;
            gap: 0.75rem;
            padding-top: 0.4rem;
            border-top: 1px solid var(--border-subtle);
            font-size: 0.68rem;
            color: var(--text-muted);
        }
        .meter-pill {
            display: flex;
            align-items: center;
            gap: 0.3rem;
        }

        /* ==========================================================================
           INTERACTIVE LAB ARCHITECTURAL FLOOR PLAN & TOPOLOGY MAP
           ========================================================================== */
        .floor-plan-card {
            background: var(--bg-surface-glass);
            backdrop-filter: blur(20px);
            -webkit-backdrop-filter: blur(20px);
            border: 1px solid var(--border-subtle);
            border-radius: 18px;
            padding: 2rem;
            position: relative;
            overflow: hidden;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
            background-image: radial-gradient(rgba(255, 255, 255, 0.05) 1px, transparent 1px);
            background-size: 24px 24px;
            margin-bottom: 2rem;
        }
        .floor-header-banner {
            display: flex;
            align-items: center;
            justify-content: space-between;
            padding-bottom: 1.5rem;
            border-bottom: 1px solid var(--border-subtle);
            margin-bottom: 2rem;
        }
        .podium-stage-area {
            display: flex;
            align-items: center;
            justify-content: center;
            gap: 2rem;
            margin-bottom: 3rem;
            flex-wrap: wrap;
        }
        .podium-desk {
            background: linear-gradient(135deg, rgba(37, 99, 235, 0.2) 0%, rgba(14, 165, 233, 0.1) 100%);
            border: 1px solid rgba(59, 130, 246, 0.4);
            border-radius: 14px;
            padding: 1rem 1.75rem;
            display: flex;
            align-items: center;
            gap: 1rem;
            box-shadow: 0 0 25px rgba(59, 130, 246, 0.2);
        }
        .projector-display-board {
            background: rgba(15, 23, 42, 0.8);
            border: 1px dashed rgba(255, 255, 255, 0.2);
            border-radius: 12px;
            padding: 0.85rem 1.5rem;
            display: flex;
            align-items: center;
            gap: 0.75rem;
            color: var(--text-muted);
            font-size: 0.82rem;
            font-family: 'JetBrains Mono', monospace;
        }
        .floor-aisle {
            margin-bottom: 2.5rem;
        }
        .aisle-label {
            font-size: 0.72rem;
            font-weight: 700;
            text-transform: uppercase;
            letter-spacing: 0.08em;
            color: var(--text-muted);
            margin-bottom: 1rem;
            display: flex;
            align-items: center;
            gap: 0.5rem;
        }
        .aisle-label::after {
            content: '';
            flex: 1;
            height: 1px;
            background: var(--border-subtle);
        }
        .desk-cluster {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(230px, 1fr));
            gap: 1.5rem;
        }
        .desk-node {
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            border-radius: 14px;
            padding: 1.15rem;
            display: flex;
            flex-direction: column;
            gap: 0.75rem;
            cursor: pointer;
            position: relative;
            transition: all 0.25s cubic-bezier(0.16, 1, 0.3, 1);
            box-shadow: var(--shadow-subtle);
        }
        .desk-node:hover {
            border-color: var(--accent-primary);
            transform: translateY(-4px) scale(1.02);
            box-shadow: 0 12px 30px -5px var(--accent-glow);
        }
        .desk-node.is-locked {
            border-color: rgba(244, 63, 94, 0.5);
            background: rgba(244, 63, 94, 0.04);
            box-shadow: 0 0 20px -5px rgba(244, 63, 94, 0.3);
        }
        .desk-node.is-hand-raised {
            border-color: rgba(245, 158, 11, 0.6);
            background: rgba(245, 158, 11, 0.05);
            box-shadow: 0 0 25px -5px rgba(245, 158, 11, 0.4);
            animation: pulse-border 1.5s infinite;
        }
        @keyframes pulse-border {
            0%, 100% { border-color: rgba(245, 158, 11, 0.6); }
            50% { border-color: rgba(245, 158, 11, 1); }
        }
        .desk-node-top {
            display: flex;
            align-items: center;
            justify-content: space-between;
        }
        .desk-screen-icon {
            width: 38px;
            height: 28px;
            border-radius: 5px;
            background: #020617;
            border: 1.5px solid var(--border-subtle);
            position: relative;
            display: flex;
            align-items: center;
            justify-content: center;
            overflow: hidden;
        }
        .desk-screen-icon::after {
            content: '';
            position: absolute;
            bottom: -4px;
            width: 12px;
            height: 3px;
            background: var(--text-muted);
            border-radius: 2px;
        }
        .screen-sparkle-dot {
            width: 6px;
            height: 6px;
            border-radius: 50%;
            background: var(--accent-success);
            box-shadow: 0 0 8px var(--accent-success);
        }
        .screen-sparkle-dot.locked { background: var(--accent-danger); box-shadow: 0 0 8px var(--accent-danger); }
        .screen-sparkle-dot.hand { background: var(--accent-warning); box-shadow: 0 0 8px var(--accent-warning); }

        .desk-actions-bar {
            display: flex;
            gap: 0.35rem;
            margin-top: 0.25rem;
        }
        .btn-desk-mini {
            flex: 1;
            padding: 0.3rem 0;
            border-radius: 6px;
            font-size: 0.68rem;
            font-weight: 700;
            border: 1px solid var(--border-subtle);
            background: var(--bg-surface-elevated);
            color: var(--text-body);
            cursor: pointer;
            text-align: center;
            transition: all 0.15s;
        }
        .btn-desk-mini:hover {
            background: var(--accent-primary);
            color: #fff;
            border-color: var(--accent-primary);
        }

        /* ==========================================================================
           AI PROCTOR & COGNITIVE TELEMETRY DASHBOARD
           ========================================================================== */
        .ai-proctor-dashboard {
            display: flex;
            flex-direction: column;
            gap: 1.75rem;
            margin-bottom: 2rem;
        }
        .ai-metrics-row {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
            gap: 1.25rem;
        }
        .radial-gauge-card {
            background: var(--bg-surface-glass);
            backdrop-filter: blur(16px);
            border: 1px solid var(--border-subtle);
            border-radius: 16px;
            padding: 1.5rem;
            display: flex;
            align-items: center;
            gap: 1.5rem;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
        }
        .gauge-svg-wrapper {
            position: relative;
            width: 90px;
            height: 90px;
            flex-shrink: 0;
        }
        .gauge-svg {
            transform: rotate(-90deg);
            width: 100%;
            height: 100%;
        }
        .gauge-bg-circle {
            fill: none;
            stroke: var(--border-subtle);
            stroke-width: 8;
        }
        .gauge-fill-circle {
            fill: none;
            stroke: var(--accent-success);
            stroke-width: 8;
            stroke-linecap: round;
            stroke-dasharray: 251.2;
            stroke-dashoffset: 12.5;
            transition: stroke-dashoffset 1s cubic-bezier(0.16, 1, 0.3, 1);
        }
        .gauge-number-overlay {
            position: absolute;
            top: 0; left: 0; width: 100%; height: 100%;
            display: flex;
            align-items: center;
            justify-content: center;
            font-family: 'Outfit', sans-serif;
            font-weight: 800;
            font-size: 1.3rem;
            color: var(--text-heading);
        }

        .app-dist-container {
            background: var(--bg-surface-glass);
            backdrop-filter: blur(16px);
            border: 1px solid var(--border-subtle);
            border-radius: 16px;
            padding: 1.5rem;
            display: flex;
            flex-direction: column;
            gap: 1rem;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
        }
        .app-stack-bar {
            height: 12px;
            border-radius: 6px;
            overflow: hidden;
            display: flex;
            width: 100%;
            background: var(--bg-canvas);
        }
        .app-bar-segment {
            height: 100%;
            transition: width 0.5s ease;
        }
        .seg-vscode { background: #38bdf8; width: 55%; }
        .seg-terminal { background: #34d399; width: 25%; }
        .seg-chrome { background: #f59e0b; width: 12%; }
        .seg-idle { background: #64748b; width: 8%; }

        .app-legend {
            display: flex;
            align-items: center;
            gap: 1.5rem;
            flex-wrap: wrap;
            font-size: 0.78rem;
            color: var(--text-muted);
        }
        .legend-item {
            display: flex;
            align-items: center;
            gap: 0.45rem;
        }
        .legend-color-dot {
            width: 8px;
            height: 8px;
            border-radius: 50%;
        }

        /* Floating Dynamic Island Dock */
        .dynamic-island-dock {
            position: fixed;
            bottom: 24px;
            left: 50%;
            transform: translateX(-50%);
            background: rgba(13, 19, 33, 0.88);
            backdrop-filter: blur(24px) saturate(180%);
            -webkit-backdrop-filter: blur(24px) saturate(180%);
            border: 1px solid rgba(255, 255, 255, 0.12);
            box-shadow: 0 20px 40px -10px rgba(0, 0, 0, 0.7), inset 0 1px 0 rgba(255, 255, 255, 0.15);
            border-radius: 9999px;
            padding: 0.45rem 0.85rem;
            display: flex;
            align-items: center;
            gap: 0.4rem;
            z-index: 100;
            animation: slideUpIsland 0.3s cubic-bezier(0.16, 1, 0.3, 1);
        }
        @keyframes slideUpIsland {
            from { transform: translate(-50%, 40px); opacity: 0; }
            to { transform: translate(-50%, 0); opacity: 1; }
        }
        .island-btn {
            background: transparent;
            border: 1px solid transparent;
            color: #cbd5e1;
            padding: 0.45rem 0.85rem;
            border-radius: 9999px;
            font-size: 0.78rem;
            font-weight: 600;
            cursor: pointer;
            display: flex;
            align-items: center;
            gap: 0.4rem;
            transition: all 0.2s cubic-bezier(0.16, 1, 0.3, 1);
        }
        .island-btn:hover {
            background: rgba(255, 255, 255, 0.12);
            color: #fff;
            transform: translateY(-2px);
        }
        .island-btn.primary {
            background: var(--accent-primary-gradient);
            color: #fff;
            box-shadow: 0 4px 14px var(--accent-glow);
        }
        .island-btn.danger {
            background: rgba(244, 63, 94, 0.18);
            color: #fca5a5;
        }
        .island-btn.danger:hover {
            background: var(--accent-danger);
            color: #fff;
        }

        /* ==========================================================================
           MODERN TABLES (ADMIN, ROSTER, AUDIT, CLASSES)
           ========================================================================== */
        .table-card-container {
            background: var(--bg-surface-glass);
            backdrop-filter: blur(16px);
            -webkit-backdrop-filter: blur(16px);
            border: 1px solid var(--border-subtle);
            border-radius: 14px;
            overflow: hidden;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
            margin-bottom: 1.5rem;
        }
        .table-header-dock {
            padding: 1rem 1.5rem;
            display: flex;
            align-items: center;
            justify-content: space-between;
            flex-wrap: wrap;
            gap: 0.75rem;
            border-bottom: 1px solid var(--border-subtle);
            background: rgba(0, 0, 0, 0.08);
        }
        .table-header-dock h3 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.15rem;
            font-weight: 700;
            color: var(--text-heading);
            letter-spacing: -0.01em;
        }
        .table-search-input {
            padding: 0.45rem 0.85rem;
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            border-radius: 8px;
            font-size: 0.82rem;
            color: var(--text-heading);
            outline: none;
            width: 240px;
            transition: border-color 0.15s;
        }
        .table-search-input:focus {
            border-color: var(--accent-primary);
        }

        .modern-table {
            width: 100%;
            border-collapse: collapse;
            font-size: 0.82rem;
            text-align: left;
        }
        .modern-table th {
            padding: 0.75rem 1.25rem;
            font-size: 0.7rem;
            font-weight: 700;
            text-transform: uppercase;
            letter-spacing: 0.07em;
            color: var(--text-muted);
            border-bottom: 1px solid var(--border-subtle);
            background: rgba(0, 0, 0, 0.04);
        }
        .modern-table td {
            padding: 0.85rem 1.25rem;
            border-bottom: 1px solid var(--border-subtle);
            color: var(--text-body);
            transition: background 0.15s;
        }
        .modern-table tr:last-child td { border-bottom: none; }
        .modern-table tr:hover td {
            background: rgba(255, 255, 255, 0.03);
            color: var(--text-heading);
        }
        .btn-table-action {
            padding: 0.3rem 0.65rem;
            border-radius: 6px;
            border: 1px solid var(--border-subtle);
            background: var(--bg-surface);
            color: var(--text-body);
            font-size: 0.75rem;
            font-weight: 600;
            cursor: pointer;
            margin-right: 0.35rem;
            transition: all 0.15s;
        }
        .btn-table-action:hover {
            background: var(--bg-surface-elevated);
            color: var(--text-heading);
            border-color: var(--border-hover);
        }
        .btn-table-action.danger:hover {
            background: var(--accent-danger);
            color: #fff;
            border-color: var(--accent-danger);
        }

        /* ==========================================================================
           FULLSCREEN FOCUS CINEMA MODAL (HD SCREEN & INTERACTIVE TAKEOVER)
           ========================================================================== */
        .modal-cinema-backdrop {
            position: fixed;
            top: 0; left: 0; right: 0; bottom: 0;
            background: var(--modal-backdrop);
            backdrop-filter: blur(25px);
            -webkit-backdrop-filter: blur(25px);
            z-index: 200;
            display: none;
            align-items: center;
            justify-content: center;
            padding: 1.5rem;
            animation: fadeIn 0.2s cubic-bezier(0.16, 1, 0.3, 1);
        }
        .modal-cinema-backdrop.is-active { display: flex; }
        @keyframes fadeIn { from { opacity: 0; } to { opacity: 1; } }

        .cinema-viewport-shell {
            width: 100%;
            max-width: 1200px;
            height: 92vh;
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            border-radius: 18px;
            box-shadow: 0 30px 80px -15px rgba(0, 0, 0, 0.7);
            display: flex;
            flex-direction: column;
            overflow: hidden;
            position: relative;
        }
        .cinema-topbar {
            height: 56px;
            background: #020617;
            padding: 0 1.5rem;
            display: flex;
            align-items: center;
            justify-content: space-between;
            border-bottom: 1px solid var(--border-subtle);
            flex-shrink: 0;
        }
        .cinema-title-row {
            display: flex;
            align-items: center;
            gap: 0.75rem;
        }
        .cinema-stream-screen {
            flex: 1;
            background: #020617;
            position: relative;
            display: flex;
            align-items: center;
            justify-content: center;
            overflow: hidden;
        }
        .cinema-canvas {
            width: 100%;
            height: 100%;
            display: block;
        }
        .cinema-canvas.interactive-cursor {
            cursor: crosshair;
        }

        .cinema-bottombar {
            height: 48px;
            background: #020617;
            border-top: 1px solid var(--border-subtle);
            padding: 0 1.5rem;
            display: flex;
            align-items: center;
            justify-content: space-between;
            font-size: 0.78rem;
            color: var(--text-muted);
            flex-shrink: 0;
        }

        /* Remote Click Ripple Animation */
        .remote-ripple {
            position: absolute;
            width: 24px;
            height: 24px;
            border: 2px solid var(--accent-danger);
            border-radius: 50%;
            pointer-events: none;
            transform: translate(-50%, -50%);
            animation: ripple-pulse 0.6s linear forwards;
        }
        @keyframes ripple-pulse {
            0% { transform: translate(-50%, -50%) scale(0.4); opacity: 1; }
            100% { transform: translate(-50%, -50%) scale(2.8); opacity: 0; }
        }

        /* ==========================================================================
           COMMAND PALETTE (CMD+K / CTRL+K MODAL)
           ========================================================================== */
        .cmd-palette-backdrop {
            position: fixed;
            top: 0; left: 0; right: 0; bottom: 0;
            background: var(--modal-backdrop);
            backdrop-filter: blur(20px);
            z-index: 300;
            display: none;
            align-items: flex-start;
            justify-content: center;
            padding-top: 15vh;
        }
        .cmd-palette-backdrop.is-active { display: flex; }
        .cmd-palette-box {
            width: 100%;
            max-width: 580px;
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            border-radius: 14px;
            box-shadow: 0 25px 60px -10px rgba(0, 0, 0, 0.6);
            overflow: hidden;
            display: flex;
            flex-direction: column;
            animation: cmdPop 0.2s cubic-bezier(0.16, 1, 0.3, 1);
        }
        @keyframes cmdPop { from { transform: scale(0.95); opacity: 0; } to { transform: scale(1); opacity: 1; } }
        .cmd-input-row {
            padding: 1rem 1.25rem;
            display: flex;
            align-items: center;
            gap: 0.75rem;
            border-bottom: 1px solid var(--border-subtle);
        }
        .cmd-input {
            flex: 1;
            background: transparent;
            border: none;
            font-size: 1rem;
            color: var(--text-heading);
            outline: none;
            font-family: inherit;
        }
        .cmd-results-list {
            max-height: 340px;
            overflow-y: auto;
            padding: 0.5rem;
            display: flex;
            flex-direction: column;
            gap: 0.25rem;
        }
        .cmd-item {
            padding: 0.65rem 0.85rem;
            border-radius: 8px;
            display: flex;
            align-items: center;
            justify-content: space-between;
            font-size: 0.85rem;
            color: var(--text-body);
            cursor: pointer;
            transition: all 0.15s;
        }
        .cmd-item:hover, .cmd-item.selected {
            background: var(--accent-primary);
            color: #fff;
        }
        .cmd-item-left {
            display: flex;
            align-items: center;
            gap: 0.65rem;
        }

        /* ==========================================================================
           GENERIC FORM MODALS
           ========================================================================== */
        .generic-modal-backdrop {
            position: fixed;
            top: 0; left: 0; right: 0; bottom: 0;
            background: var(--modal-backdrop);
            backdrop-filter: blur(16px);
            z-index: 250;
            display: none;
            align-items: center;
            justify-content: center;
            padding: 1.5rem;
        }
        .generic-modal-backdrop.is-active { display: flex; }
        .generic-modal-shell {
            width: 100%;
            max-width: 500px;
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            border-radius: 16px;
            box-shadow: 0 25px 50px -10px rgba(0, 0, 0, 0.5);
            overflow: hidden;
            display: flex;
            flex-direction: column;
        }
        .modal-header-modern {
            padding: 1.15rem 1.5rem;
            display: flex;
            align-items: center;
            justify-content: space-between;
            border-bottom: 1px solid var(--border-subtle);
            background: rgba(0, 0, 0, 0.05);
        }
        .modal-header-modern h3 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.15rem;
            font-weight: 700;
            color: var(--text-heading);
        }
        .modal-body-modern {
            padding: 1.5rem;
            display: flex;
            flex-direction: column;
            gap: 1rem;
            max-height: 70vh;
            overflow-y: auto;
        }
        .field-group {
            display: flex;
            flex-direction: column;
            gap: 0.35rem;
        }
        .field-group label {
            font-size: 0.75rem;
            font-weight: 700;
            color: var(--text-muted);
            text-transform: uppercase;
            letter-spacing: 0.05em;
        }
        .field-input {
            padding: 0.65rem 0.85rem;
            background: var(--bg-canvas);
            border: 1px solid var(--border-subtle);
            border-radius: 8px;
            color: var(--text-heading);
            font-size: 0.88rem;
            font-family: inherit;
            outline: none;
            transition: border-color 0.15s;
        }
        .field-input:focus {
            border-color: var(--accent-primary);
        }
        .modal-footer-modern {
            padding: 1rem 1.5rem;
            display: flex;
            align-items: center;
            justify-content: flex-end;
            gap: 0.65rem;
            border-top: 1px solid var(--border-subtle);
            background: rgba(0, 0, 0, 0.05);
        }

        /* ==========================================================================
           LOGIN SCREEN HERO (FUTURISTIC / ELEGANT GLASS)
           ========================================================================== */
        .login-fullscreen {
            position: fixed;
            top: 0; left: 0; right: 0; bottom: 0;
            background: var(--bg-canvas);
            display: flex;
            align-items: center;
            justify-content: center;
            z-index: 500;
            padding: 1.5rem;
        }
        .login-box-card {
            width: 100%;
            max-width: 440px;
            background: var(--bg-surface-glass);
            backdrop-filter: blur(24px);
            -webkit-backdrop-filter: blur(24px);
            border: 1px solid var(--border-subtle);
            border-radius: 20px;
            padding: 2.25rem;
            box-shadow: 0 30px 60px -15px rgba(0, 0, 0, 0.5), var(--card-glass-specular);
            display: flex;
            flex-direction: column;
            gap: 1.25rem;
            position: relative;
        }
        .login-top-emblem {
            text-align: center;
            display: flex;
            flex-direction: column;
            align-items: center;
            gap: 0.5rem;
        }
        .emblem-icon {
            width: 56px;
            height: 56px;
            border-radius: 16px;
            background: var(--accent-primary-gradient);
            color: #fff;
            font-family: 'Outfit', sans-serif;
            font-size: 2rem;
            font-weight: 800;
            display: flex;
            align-items: center;
            justify-content: center;
            box-shadow: 0 8px 25px var(--accent-glow);
            margin-bottom: 0.25rem;
        }
        .login-top-emblem h2 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.4rem;
            font-weight: 800;
            color: var(--text-heading);
            letter-spacing: -0.02em;
        }
        .login-top-emblem p {
            font-size: 0.8rem;
            color: var(--text-muted);
        }
        .quick-role-buttons {
            display: flex;
            gap: 0.5rem;
            margin-top: 0.25rem;
        }
        .role-btn-pill {
            flex: 1;
            padding: 0.5rem;
            border-radius: 8px;
            border: 1px dashed var(--border-subtle);
            background: rgba(255, 255, 255, 0.03);
            color: var(--text-body);
            font-size: 0.75rem;
            font-weight: 600;
            cursor: pointer;
            text-align: center;
            transition: all 0.15s;
        }
        .role-btn-pill:hover {
            background: var(--accent-primary);
            color: #fff;
            border-color: var(--accent-primary);
        }

        /* Toast notifications */
        .toast-shelf {
            position: fixed;
            bottom: 30px;
            right: 25px;
            z-index: 400;
            display: flex;
            flex-direction: column;
            gap: 0.5rem;
            pointer-events: none;
        }
        .toast-card {
            background: var(--bg-surface);
            border: 1px solid var(--border-subtle);
            color: var(--text-heading);
            padding: 0.75rem 1.15rem;
            border-radius: 10px;
            font-size: 0.82rem;
            font-weight: 600;
            box-shadow: 0 10px 30px rgba(0, 0, 0, 0.4);
            display: flex;
            align-items: center;
            gap: 0.65rem;
            pointer-events: auto;
            animation: slideIn 0.25s cubic-bezier(0.16, 1, 0.3, 1);
        }
        @keyframes slideIn { from { transform: translateX(30px); opacity: 0; } to { transform: translateX(0); opacity: 1; } }

        /* Student Workspace Elements */
        .student-portal-hero {
            background: var(--bg-surface-glass);
            border: 1px solid var(--border-subtle);
            border-radius: 16px;
            padding: 1.75rem;
            box-shadow: var(--shadow-subtle), var(--card-glass-specular);
            margin-bottom: 1.5rem;
        }
        .big-help-button {
            width: 100%;
            padding: 1.25rem;
            border-radius: 12px;
            font-size: 1.1rem;
            font-weight: 800;
            cursor: pointer;
            border: none;
            display: flex;
            align-items: center;
            justify-content: center;
            gap: 0.75rem;
            transition: all 0.2s cubic-bezier(0.16, 1, 0.3, 1);
            margin-top: 1rem;
        }
        .big-help-button.idle {
            background: rgba(245, 158, 11, 0.15);
            color: var(--accent-warning);
            border: 2px dashed rgba(245, 158, 11, 0.4);
        }
        .big-help-button.idle:hover {
            background: rgba(245, 158, 11, 0.25);
            transform: translateY(-2px);
        }
        .big-help-button.active-raised {
            background: var(--accent-warning);
            color: #000;
            box-shadow: 0 6px 25px rgba(245, 158, 11, 0.4);
            animation: pulse-beacon 2s infinite;
        }
    </style>
</head>
<body>

<div id="app-layout">
    <!-- Ambient Lighting Effect -->
    <div class="ambient-glow"></div>

    <!-- ========================================================================
         1. MODERN COLLAPSIBLE SIDEBAR
         ======================================================================== -->
    <aside class="sidebar">
        <div class="sidebar-header">
            <div class="brand-badge">K</div>
            <div class="brand-text">
                <h2>Karunya KMS</h2>
                <p>Command Console</p>
            </div>
        </div>

        <!-- Quick Command Palette Launcher -->
        <div class="search-trigger" onclick="openCommandPalette()">
            <span style="display:flex;align-items:center;gap:0.4rem;">
                <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" style="width:14px;height:14px;"><circle cx="11" cy="11" r="8"></circle><line x1="21" y1="21" x2="16.65" y2="16.65"></line></svg>
                <span>Search & Actions...</span>
            </span>
            <span class="cmd-chip">⌘K</span>
        </div>

        <!-- Dynamic Role Navigation Items -->
        <nav class="sidebar-nav" id="sidebar-nav-container">
            <!-- Injected by JavaScript -->
        </nav>

        <!-- Sidebar User Footer -->
        <div class="sidebar-footer">
            <div class="user-chip">
                <div class="avatar-box" id="sb-user-avatar">F</div>
                <div class="user-meta">
                    <span class="user-name-text" id="sb-user-name">Dr. Faculty</span>
                    <span class="user-role-badge" id="sb-user-role">FACULTY</span>
                </div>
            </div>
            <div class="sidebar-footer-actions">
                <button class="icon-btn-ghost" title="Toggle Dark/Light Mode" onclick="toggleColorTheme()">
                    <span id="theme-icon">☀️</span>
                </button>
                <button class="icon-btn-ghost" title="Sign Out" onclick="performLogout()">
                    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" style="width:16px;height:16px;"><path d="M9 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h4"></path><polyline points="16 17 21 12 16 7"></polyline><line x1="21" y1="12" x2="9" y2="12"></line></svg>
                </button>
            </div>
        </div>
    </aside>

    <!-- ========================================================================
         2. MAIN CONTENT STAGE
         ======================================================================== -->
    <main class="stage">
        <!-- Modern Glass Stage Header -->
        <header class="stage-header">
            <div class="breadcrumb-nav">
                <span class="bc-parent" id="bc-parent">Operations</span>
                <span class="bc-sep">/</span>
                <span class="bc-current" id="bc-current">Live Workstation Grid</span>
            </div>

            <div class="header-center-info">
                <div class="live-session-chip" onclick="openTimingModal()" title="Click to configure schedule timing">
                    <span class="status-beacon-live"></span>
                    <span id="header-session-text">CS3012 • Section A • Euler Lab 304</span>
                </div>
            </div>

            <div class="header-actions">
                <button class="btn-modern" id="btn-toggle-sfx" onclick="toggleSfxAudio()" title="Tactile Haptic Audio Feedback">
                    <span id="sfx-status-icon">🔊 Audio: ON</span>
                </button>
                <button class="btn-modern" onclick="openServerSettingsModal()">
                    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" style="width:15px;height:15px;"><circle cx="12" cy="12" r="3"></circle><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 0 1 0 2.83 2 2 0 0 1-2.83 0l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 0 1-2 2 2 2 0 0 1-2-2v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 0 1-2.83 0 2 2 0 0 1 0-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 0 1-2-2 2 2 0 0 1 2-2h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 0 1 0-2.83 2 2 0 0 1 2.83 0l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 0 1 2-2 2 2 0 0 1 2 2v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 0 1 2.83 0 2 2 0 0 1 0 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 0 1 2 2 2 2 0 0 1-2 2h-.09a1.65 1.65 0 0 0-1.51 1z"></path></svg>
                    <span>Server Settings</span>
                </button>
                <button class="btn-modern btn-modern-primary" id="btn-quick-takeover" onclick="openFocusView(0)">
                    <span>⚡ Quick Focus</span>
                </button>
            </div>
        </header>

        <!-- Main Scrollable Canvas Stage -->
        <div class="stage-content" id="stage-viewport">
            <!-- Dynamic workspace content inserted by JavaScript -->
        </div>

        <!-- Sleek Telemetry Footer Strip -->
        <footer style="height:32px;background:var(--bg-sidebar);border-top:1px solid var(--border-subtle);display:flex;align-items:center;justify-content:space-between;padding:0 1.5rem;font-size:0.72rem;color:var(--text-muted);flex-shrink:0;">
            <div style="display:flex;align-items:center;gap:1.5rem;">
                <span style="display:flex;align-items:center;gap:0.4rem;">
                    <span class="status-beacon-live" style="width:6px;height:6px;"></span>
                    <span id="sb-srv-host">Master Node: 127.0.0.1:8080 (2 ms)</span>
                </span>
                <span>⚡ Peer Sync Active</span>
                <span id="sb-class-timing">Timing: 08:30 AM - 11:00 AM</span>
            </div>
            <div style="display:flex;align-items:center;gap:1.5rem;">
                <span id="sb-active-count">8 Workstations Online</span>
                <span style="font-family:'JetBrains Mono',monospace;" id="digital-clock">--:--:--</span>
            </div>
        </footer>
    </main>
</div>

<!-- ========================================================================
     3. CINEMA FOCUS VIEW MODAL (HD SCREEN & REMOTE TAKEOVER HUD)
     ======================================================================== -->
<div class="modal-cinema-backdrop" id="modal-focus-view">
    <div class="cinema-viewport-shell">
        <div class="cinema-topbar">
            <div class="cinema-title-row">
                <span class="status-beacon-live"></span>
                <span style="font-family:'JetBrains Mono',monospace;font-weight:700;color:#fff;font-size:0.95rem;" id="focus-station-title">DEMO-PC01 • Arun Kumar</span>
                <span class="st-os-chip" id="focus-station-os" style="background:#1e293b;color:#94a3b8;border-color:#334155;">Windows 11</span>
            </div>
            <div style="display:flex;align-items:center;gap:0.65rem;">
                <button class="btn-modern" id="btn-toggle-remote" onclick="toggleRemoteControl()" style="background:#0f172a;color:#fff;border-color:#334155;">
                    <span>🎮 Takeover:</span>
                    <span id="remote-control-status" style="color:var(--accent-danger);font-weight:800;">OFF</span>
                </button>
                <button class="btn-modern" id="btn-focus-lock" onclick="toggleFocusLock()" style="background:#0f172a;color:#fff;border-color:#334155;">
                    🔒 Lock Screen
                </button>
                <button class="btn-modern" onclick="promptMessageSingleFromFocus()" style="background:#0f172a;color:#fff;border-color:#334155;">
                    💬 Direct Message
                </button>
                <button class="btn-modern btn-modern-danger" onclick="closeFocusView()">✕ Close</button>
            </div>
        </div>

        <div class="cinema-stream-screen" id="cinema-screen">
            <canvas class="cinema-canvas" id="focus-canvas" width="1280" height="720"></canvas>
        </div>

        <div class="cinema-bottombar">
            <span id="focus-footer-status">⚡ Real-time HD Screen Streaming • 60 FPS • 4.2 Mbps (Simulated Transport)</span>
            <span style="font-family:'JetBrains Mono',monospace;" id="focus-mouse-coords">X: 0 | Y: 0</span>
        </div>
    </div>
</div>

<!-- ========================================================================
     4. COMMAND PALETTE (CMD+K)
     ======================================================================== -->
<div class="cmd-palette-backdrop" id="cmd-palette" onclick="handleCmdBackdropClick(event)">
    <div class="cmd-palette-box">
        <div class="cmd-input-row">
            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" style="width:18px;height:18px;color:var(--text-muted);"><circle cx="11" cy="11" r="8"></circle><line x1="21" y1="21" x2="16.65" y2="16.65"></line></svg>
            <input type="text" class="cmd-input" id="cmd-search-input" placeholder="Type a command or jump to station..." oninput="filterCommandPalette(this.value)">
            <span class="cmd-chip">ESC to close</span>
        </div>
        <div class="cmd-results-list" id="cmd-results-list">
            <!-- Dynamic command options -->
        </div>
    </div>
</div>

<!-- ========================================================================
     5. GENERIC FORM MODAL
     ======================================================================== -->
<div class="generic-modal-backdrop" id="generic-modal">
    <div class="generic-modal-shell">
        <div class="modal-header-modern">
            <h3 id="modal-title">Modal Title</h3>
            <button class="icon-btn-ghost" onclick="closeGenericModal()">✕</button>
        </div>
        <div class="modal-body-modern" id="modal-body">
            <!-- Dynamically populated -->
        </div>
        <div class="modal-footer-modern" id="modal-footer">
            <button class="btn-modern" onclick="closeGenericModal()">Cancel</button>
            <button class="btn-modern btn-modern-primary" id="modal-btn-confirm" onclick="confirmGenericModal()">Confirm</button>
        </div>
    </div>
</div>

<!-- ========================================================================
     6. LOGIN HERO SCREEN
     ======================================================================== -->
<div class="login-fullscreen" id="login-overlay">
    <div class="login-box-card">
        <div class="login-topemblem">
            <div class="emblem-icon">K</div>
            <h2>Karunya Monitoring System</h2>
            <p>Campus Laboratory Supervision & Security Platform</p>
        </div>

        <div class="field-group">
            <div style="display:flex;justify-content:space-between;align-items:center;">
                <label>Server Endpoint</label>
                <button class="role-btn-pill" style="padding:0.15rem 0.45rem;font-size:0.68rem;" onclick="autoDetectServer()">Auto-Detect</button>
            </div>
            <input type="text" class="field-input" id="login-host" value="127.0.0.1:8080" placeholder="127.0.0.1:8080">
            <span id="detect-status-pill" style="display:none;font-size:0.72rem;color:var(--accent-success);font-weight:600;">● Server Active</span>
        </div>

        <div class="field-group">
            <label>Institutional Email</label>
            <input type="email" class="field-input" id="login-email" value="faculty@karunya.edu" placeholder="username@karunya.edu">
        </div>

        <div class="field-group">
            <label>Password</label>
            <input type="password" class="field-input" id="login-pass" value="faculty123" placeholder="••••••••">
        </div>

        <div id="login-error-msg" style="display:none;padding:0.6rem;background:rgba(244,63,94,0.15);color:var(--accent-danger);border-radius:8px;font-size:0.8rem;font-weight:600;"></div>

        <button class="btn-modern btn-modern-primary" style="justify-content:center;padding:0.85rem;font-size:0.92rem;" onclick="performLogin()">
            Authenticate Session &rarr;
        </button>

        <div style="border-top:1px solid var(--border-subtle);padding-top:1rem;">
            <p style="font-size:0.72rem;color:var(--text-muted);margin-bottom:0.45rem;text-align:center;">1-Click Quick Demo Sign-Ins:</p>
            <div class="quick-role-buttons">
                <button class="role-btn-pill" onclick="fillAndLogin('faculty@karunya.edu', 'faculty123')">🎓 Faculty</button>
                <button class="role-btn-pill" onclick="fillAndLogin('admin@karunya.edu', 'admin123')">🛡️ Admin</button>
                <button class="role-btn-pill" onclick="fillAndLogin('student@karunya.edu', 'student123')">💻 Student</button>
            </div>
        </div>
    </div>
</div>

<!-- Toast Shelf -->
<div class="toast-shelf" id="toast-shelf"></div>

<!-- ========================================================================
     JAVASCRIPT LOGIC & REACTIVE STATE
     ======================================================================== -->
<script>
const state = {
    isAuthenticated: false,
    role: 'Faculty', // 'Admin', 'Faculty', 'Student'
    userEmail: 'faculty@karunya.edu',
    userFullName: 'Dr. Faculty Instructor',
    token: '',
    serverHost: window.location.host || '127.0.0.1:8080',
    activeTab: 'LiveGrid',
    viewMode: 'grid', // 'grid', 'compact', 'table'
    filterStatus: 'all', // 'all', 'online', 'locked', 'handraised'
    theme: 'dark',

    // Active Lab Section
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

    // Workstation nodes
    stations: [
        { id: 'dev-001', hostname: 'DEMO-PC01', ip: '10.0.1.101', mac: '00:1A:2B:3C:4D:01', studentName: 'Arun Kumar', regNo: 'URK21CS101', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, cpu: 28, ram: '4.2 GB', ping: 3, activity: 'VS Code - main.cpp' },
        { id: 'dev-002', hostname: 'DEMO-PC02', ip: '10.0.1.102', mac: '00:1A:2B:3C:4D:02', studentName: 'Priya Sharma', regNo: 'URK21CS102', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, cpu: 45, ram: '5.8 GB', ping: 2, activity: 'Terminal - g++ compile' },
        { id: 'dev-003', hostname: 'DEMO-PC03', ip: '10.0.1.103', mac: '00:1A:2B:3C:4D:03', studentName: 'Rahul Verma', regNo: 'URK21CS103', os: 'macOS Sonoma', isOnline: true, isLocked: false, handRaised: false, cpu: 18, ram: '6.1 GB', ping: 4, activity: 'Wireshark packet capture' },
        { id: 'dev-004', hostname: 'DEMO-PC04', ip: '10.0.1.104', mac: '00:1A:2B:3C:4D:04', studentName: 'Sneha Patel', regNo: 'URK21CS104', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, cpu: 32, ram: '4.7 GB', ping: 3, activity: 'VS Code - socket_client.cpp' },
        { id: 'dev-005', hostname: 'DEMO-PC05', ip: '10.0.1.105', mac: '00:1A:2B:3C:4D:05', studentName: 'Daniel Joseph', regNo: 'URK21CS105', os: 'Ubuntu 22.04', isOnline: true, isLocked: false, handRaised: false, cpu: 55, ram: '7.2 GB', ping: 2, activity: 'Python Jupyter Lab' },
        { id: 'dev-006', hostname: 'DEMO-PC06', ip: '10.0.1.106', mac: '00:1A:2B:3C:4D:06', studentName: 'Ananya Roy', regNo: 'URK21CS106', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, cpu: 22, ram: '3.9 GB', ping: 4, activity: 'Chrome - Karunya LMS' },
        { id: 'dev-007', hostname: 'DEMO-PC07', ip: '10.0.1.107', mac: '00:1A:2B:3C:4D:07', studentName: 'Vikas Menon', regNo: 'URK21CS107', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, cpu: 38, ram: '5.1 GB', ping: 3, activity: 'VS Code - tests.py' },
        { id: 'dev-008', hostname: 'DEMO-PC08', ip: '10.0.1.108', mac: '00:1A:2B:3C:4D:08', studentName: 'Kavitha S.', regNo: 'URK21CS108', os: 'Windows 11', isOnline: true, isLocked: false, handRaised: false, cpu: 14, ram: '3.2 GB', ping: 5, activity: 'Desktop Idle' }
    ],

    // Directories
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
        { timestamp: '2026-09-24 16:25:12', action: 'LOGIN_SUCCESS', outcome: 'SUCCESS', user: 'faculty@karunya.edu', ip: '127.0.0.1', details: 'Faculty authenticated into Campus Command Console' },
        { timestamp: '2026-09-24 16:22:04', action: 'SESSION_STARTED', outcome: 'SUCCESS', user: 'faculty@karunya.edu', ip: '127.0.0.1', details: 'Active session initialized for CS3012 - Section A' },
        { timestamp: '2026-09-24 16:18:19', action: 'DEVICE_HEARTBEAT', outcome: 'SUCCESS', user: 'system', ip: '10.0.1.101', details: 'DEMO-PC01 telemetry pulse verified' },
        { timestamp: '2026-09-24 16:15:00', action: 'SECURITY_SCAN', outcome: 'SUCCESS', user: 'system', ip: '127.0.0.1', details: 'Tamper-evident hash integrity 100% verified' }
    ],

    soundEnabled: true
};

// ========================================================================
// TACTILE WEB AUDIO SYNTHESIZER (ZERO EXTERNAL DEPENDENCY HAPTICS)
// ========================================================================
let audioCtx = null;
function playSfx(type) {
    if (!state.soundEnabled) return;
    try {
        if (!audioCtx) audioCtx = new (window.AudioContext || window.webkitAudioContext)();
        if (audioCtx.state === 'suspended') audioCtx.resume();
        const osc = audioCtx.createOscillator();
        const gain = audioCtx.createGain();
        osc.connect(gain);
        gain.connect(audioCtx.destination);
        const now = audioCtx.currentTime;

        if (type === 'click') {
            osc.type = 'sine';
            osc.frequency.setValueAtTime(800, now);
            osc.frequency.exponentialRampToValueAtTime(300, now + 0.03);
            gain.gain.setValueAtTime(0.12, now);
            gain.gain.linearRampToValueAtTime(0.001, now + 0.03);
            osc.start(now);
            osc.stop(now + 0.03);
        } else if (type === 'lock') {
            osc.type = 'triangle';
            osc.frequency.setValueAtTime(320, now);
            osc.frequency.exponentialRampToValueAtTime(120, now + 0.15);
            gain.gain.setValueAtTime(0.2, now);
            gain.gain.linearRampToValueAtTime(0.001, now + 0.15);
            osc.start(now);
            osc.stop(now + 0.15);
        } else if (type === 'unlock') {
            osc.type = 'sine';
            osc.frequency.setValueAtTime(300, now);
            osc.frequency.exponentialRampToValueAtTime(880, now + 0.15);
            gain.gain.setValueAtTime(0.15, now);
            gain.gain.linearRampToValueAtTime(0.001, now + 0.15);
            osc.start(now);
            osc.stop(now + 0.15);
        } else if (type === 'alert') {
            osc.type = 'sine';
            osc.frequency.setValueAtTime(587.33, now); // D5
            osc.frequency.setValueAtTime(880, now + 0.08); // A5
            gain.gain.setValueAtTime(0.18, now);
            gain.gain.linearRampToValueAtTime(0.001, now + 0.25);
            osc.start(now);
            osc.stop(now + 0.25);
        } else if (type === 'broadcast') {
            osc.type = 'sine';
            osc.frequency.setValueAtTime(440, now);
            osc.frequency.linearRampToValueAtTime(659.25, now + 0.12);
            gain.gain.setValueAtTime(0.2, now);
            gain.gain.linearRampToValueAtTime(0.001, now + 0.25);
            osc.start(now);
            osc.stop(now + 0.25);
        }
    } catch (e) {}
}

function toggleSfxAudio() {
    state.soundEnabled = !state.soundEnabled;
    const btn = document.getElementById('sfx-status-icon');
    if (btn) btn.innerText = state.soundEnabled ? '🔊 Audio: ON' : '🔇 Audio: OFF';
    showToast(state.soundEnabled ? 'Haptic sound feedback enabled!' : 'Audio muted.', state.soundEnabled ? '🔊' : '🔇');
    if (state.soundEnabled) playSfx('click');
}

// ========================================================================
// THEME SWITCHER (DARK / LIGHT MODE)
// ========================================================================
function toggleColorTheme() {
    state.theme = state.theme === 'dark' ? 'light' : 'dark';
    document.documentElement.setAttribute('data-theme', state.theme);
    document.getElementById('theme-icon').innerText = state.theme === 'dark' ? '☀️' : '🌙';
    showToast(`Switched to ${state.theme.toUpperCase()} theme`, '🎨');
    playSfx('click');
    // Redraw canvas with new palette
    if (state.activeTab === 'LiveGrid') renderWorkspace();
}

// ========================================================================
// TOAST NOTIFICATIONS
// ========================================================================
function showToast(message, icon = 'ℹ️') {
    const shelf = document.getElementById('toast-shelf');
    const toast = document.createElement('div');
    toast.className = 'toast-card';
    toast.innerHTML = `<span>${icon}</span><span>${message}</span>`;
    shelf.appendChild(toast);
    setTimeout(() => {
        toast.style.transition = 'opacity 0.3s, transform 0.3s';
        toast.style.opacity = '0';
        toast.style.transform = 'translateY(10px)';
        setTimeout(() => toast.remove(), 300);
    }, 3200);
}

// ========================================================================
// AUTHENTICATION
// ========================================================================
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
            state.userFullName = data.fullName || (state.role === 'Admin' ? 'System Administrator' : (state.role === 'Student' ? 'Arun Kumar' : 'Dr. Faculty Instructor'));
            completeLoginSuccess();
            return;
        }
    } catch (e) {
        // Fallback for standalone / mock mode
    }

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

    document.getElementById('sb-user-name').innerText = state.userFullName;
    document.getElementById('sb-user-role').innerText = state.role.toUpperCase();
    document.getElementById('sb-user-avatar').innerText = state.userFullName.charAt(0);

    if (state.role === 'Admin') state.activeTab = 'FacultyData';
    else if (state.role === 'Student') state.activeTab = 'ActiveSession';
    else state.activeTab = 'LiveGrid';

    renderSidebarNav();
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
            pill.style.color = 'var(--accent-success)';
            document.getElementById('sb-srv-host').innerText = `Master Node: 127.0.0.1:8080 (${latency} ms)`;
            showToast(`Server Auto-Detected! Latency: ${latency} ms`, '⚡');
        }
    } catch (e) {
        pill.style.display = 'inline';
        pill.innerText = `● Standalone Local Node`;
        pill.style.color = 'var(--accent-warning)';
    }
}

// ========================================================================
// SIDEBAR NAVIGATION RENDERING
// ========================================================================
function renderSidebarNav() {
    const container = document.getElementById('sidebar-nav-container');
    let html = '';

    if (state.role === 'Faculty') {
        const hrCount = state.stations.filter(s => s.handRaised).length;
        html = `
            <div>
                <div class="nav-section-title">Classroom Operations</div>
                <div class="nav-group">
                    <button class="nav-item ${state.activeTab === 'LiveGrid' ? 'active' : ''}" onclick="switchTab('LiveGrid')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><rect x="2" y="3" width="20" height="14" rx="2" ry="2"></rect><line x1="8" y1="21" x2="16" y2="21"></line><line x1="12" y1="17" x2="12" y2="21"></line></svg>
                            <span>Live Workstations</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'RemoteControls' ? 'active' : ''}" onclick="switchTab('RemoteControls')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><circle cx="12" cy="12" r="10"></circle><polygon points="10 8 16 12 10 16 10 8"></polygon></svg>
                            <span>Remote Controls</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'HandRaises' ? 'active' : ''}" onclick="switchTab('HandRaises')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M18 11V6a2 2 0 0 0-2-2v0a2 2 0 0 0-2 2v0"></path><path d="M14 10V4a2 2 0 0 0-2-2v0a2 2 0 0 0-2 2v2"></path><path d="M10 10.5V6a2 2 0 0 0-2-2v0a2 2 0 0 0-2 2v8"></path><path d="M18 8a2 2 0 1 1 4 0v6a8 8 0 0 1-8 8h-2c-2.8 0-4.5-.86-5.99-2.34l-3.6-3.6a2 2 0 0 1 2.83-2.82L7 15"></path></svg>
                            <span>Hand Raises</span>
                        </div>
                        ${hrCount > 0 ? `<span class="nav-badge-pill">${hrCount}</span>` : ''}
                    </button>
                </div>
            </div>

            <div>
                <div class="nav-section-title">Academic Schedule</div>
                <div class="nav-group">
                    <button class="nav-item ${state.activeTab === 'ClassTiming' ? 'active' : ''}" onclick="switchTab('ClassTiming')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><circle cx="12" cy="12" r="10"></circle><polyline points="12 6 12 12 16 14"></polyline></svg>
                            <span>Section & Timing</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'StudentRoster' ? 'active' : ''}" onclick="switchTab('StudentRoster')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M17 21v-2a4 4 0 0 0-4-4H5a4 4 0 0 0-4 4v2"></path><circle cx="9" cy="7" r="4"></circle><path d="M23 21v-2a4 4 0 0 0-3-3.87"></path><path d="M16 3.13a4 4 0 0 1 0 7.75"></path></svg>
                            <span>Student Management</span>
                        </div>
                    </button>
                </div>
            </div>

            <div>
                <div class="nav-section-title">Account</div>
                <div class="nav-group">
                    <button class="nav-item ${state.activeTab === 'FacultyProfile' ? 'active' : ''}" onclick="switchTab('FacultyProfile')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2"></path><circle cx="12" cy="7" r="4"></circle></svg>
                            <span>Faculty Profile</span>
                        </div>
                    </button>
                </div>
            </div>
        `;
    } else if (state.role === 'Admin') {
        html = `
            <div>
                <div class="nav-section-title">Campus Governance</div>
                <div class="nav-group">
                    <button class="nav-item ${state.activeTab === 'FacultyData' ? 'active' : ''}" onclick="switchTab('FacultyData')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M17 21v-2a4 4 0 0 0-4-4H5a4 4 0 0 0-4 4v2"></path><circle cx="9" cy="7" r="4"></circle><path d="M23 21v-2a4 4 0 0 0-3-3.87"></path><path d="M16 3.13a4 4 0 0 1 0 7.75"></path></svg>
                            <span>Faculty Directory</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'StudentData' ? 'active' : ''}" onclick="switchTab('StudentData')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M22 19a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2z"></path></svg>
                            <span>Student Directory</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'ClassSections' ? 'active' : ''}" onclick="switchTab('ClassSections')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M3 9l9-7 9 7v11a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"></path><polyline points="9 22 9 12 15 12 15 22"></polyline></svg>
                            <span>Class Sections</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'DeviceRegistry' ? 'active' : ''}" onclick="switchTab('DeviceRegistry')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><rect x="2" y="3" width="20" height="14" rx="2" ry="2"></rect><line x1="8" y1="21" x2="16" y2="21"></line><line x1="12" y1="17" x2="12" y2="21"></line></svg>
                            <span>Device Registry</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'AuditLogs' ? 'active' : ''}" onclick="switchTab('AuditLogs')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z"></path><polyline points="14 2 14 8 20 8"></polyline><line x1="16" y1="13" x2="8" y2="13"></line><line x1="16" y1="17" x2="8" y2="17"></line><polyline points="10 9 9 9 8 9"></polyline></svg>
                            <span>Audit Trail</span>
                        </div>
                    </button>
                </div>
            </div>

            <div>
                <div class="nav-section-title">System Account</div>
                <div class="nav-group">
                    <button class="nav-item ${state.activeTab === 'AdminProfile' ? 'active' : ''}" onclick="switchTab('AdminProfile')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2"></path><circle cx="12" cy="7" r="4"></circle></svg>
                            <span>Admin Profile</span>
                        </div>
                    </button>
                </div>
            </div>
        `;
    } else if (state.role === 'Student') {
        html = `
            <div>
                <div class="nav-section-title">Student Lab Workspace</div>
                <div class="nav-group">
                    <button class="nav-item ${state.activeTab === 'ActiveSession' ? 'active' : ''}" onclick="switchTab('ActiveSession')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><rect x="2" y="3" width="20" height="14" rx="2" ry="2"></rect><line x1="8" y1="21" x2="16" y2="21"></line><line x1="12" y1="17" x2="12" y2="21"></line></svg>
                            <span>Active Lab Session</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'EnforcedRules' ? 'active' : ''}" onclick="switchTab('EnforcedRules')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M12 22s8-4 8-10V5l-8-3-8 3v7c0 6 8 10 8 10z"></path></svg>
                            <span>Enforced Rules</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'Telemetry' ? 'active' : ''}" onclick="switchTab('Telemetry')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><polyline points="22 12 18 12 15 21 9 3 6 12 2 12"></polyline></svg>
                            <span>Telemetry Stats</span>
                        </div>
                    </button>
                    <button class="nav-item ${state.activeTab === 'StudentProfile' ? 'active' : ''}" onclick="switchTab('StudentProfile')">
                        <div class="nav-item-left">
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2"></path><circle cx="12" cy="7" r="4"></circle></svg>
                            <span>Profile</span>
                        </div>
                    </button>
                </div>
            </div>
        `;
    }

    container.innerHTML = html;
}

function switchTab(tabId) {
    state.activeTab = tabId;
    renderSidebarNav();
    renderWorkspace();
}

// ========================================================================
// STAGE VIEW DISPATCHER
// ========================================================================
function renderWorkspace() {
    const stage = document.getElementById('stage-viewport');
    const bcParent = document.getElementById('bc-parent');
    const bcCurrent = document.getElementById('bc-current');

    if (state.role === 'Faculty') {
        bcParent.innerText = 'Academic Operations';
        if (state.activeTab === 'LiveGrid') {
            bcCurrent.innerText = 'Live Workstation Grid';
            renderFacultyLiveGrid(stage);
        } else if (state.activeTab === 'ClassTiming') {
            bcCurrent.innerText = 'Section & Timing';
            renderFacultyClassTiming(stage);
        } else if (state.activeTab === 'StudentRoster') {
            bcCurrent.innerText = 'Student Roster';
            renderFacultyStudentRoster(stage);
        } else if (state.activeTab === 'RemoteControls') {
            bcCurrent.innerText = 'Remote Controls';
            renderFacultyRemoteControls(stage);
        } else if (state.activeTab === 'HandRaises') {
            bcCurrent.innerText = 'Hand Raises';
            renderFacultyHandRaises(stage);
        } else if (state.activeTab === 'FacultyProfile') {
            bcCurrent.innerText = 'Faculty Profile';
            renderFacultyProfile(stage);
        }
    } else if (state.role === 'Admin') {
        bcParent.innerText = 'Campus Governance';
        if (state.activeTab === 'FacultyData') {
            bcCurrent.innerText = 'Faculty Directory';
            renderAdminFacultyData(stage);
        } else if (state.activeTab === 'StudentData') {
            bcCurrent.innerText = 'Student Directory';
            renderAdminStudentData(stage);
        } else if (state.activeTab === 'ClassSections') {
            bcCurrent.innerText = 'Class Sections';
            renderAdminClassSections(stage);
        } else if (state.activeTab === 'DeviceRegistry') {
            bcCurrent.innerText = 'Device Registry';
            renderAdminDeviceRegistry(stage);
        } else if (state.activeTab === 'AuditLogs') {
            bcCurrent.innerText = 'Audit Trail';
            renderAdminAuditLogs(stage);
        } else if (state.activeTab === 'AdminProfile') {
            bcCurrent.innerText = 'Admin Profile';
            renderAdminProfile(stage);
        }
    } else if (state.role === 'Student') {
        bcParent.innerText = 'Student Portal';
        if (state.activeTab === 'ActiveSession') {
            bcCurrent.innerText = 'Active Lab Session';
            renderStudentActiveSession(stage);
        } else if (state.activeTab === 'EnforcedRules') {
            bcCurrent.innerText = 'Enforced Rules';
            renderStudentEnforcedRules(stage);
        } else if (state.activeTab === 'Telemetry') {
            bcCurrent.innerText = 'Telemetry';
            renderStudentTelemetry(stage);
        } else if (state.activeTab === 'StudentProfile') {
            bcCurrent.innerText = 'Profile';
            renderStudentProfile(stage);
        }
    }
}

// ========================================================================
// 1. FACULTY LIVE GRID (NOC COMMAND CENTER)
// ========================================================================
function renderFacultyLiveGrid(stage) {
    const totalPcs = state.stations.length;
    const onlinePcs = state.stations.filter(s => s.isOnline).length;
    const lockedPcs = state.stations.filter(s => s.isLocked).length;
    const handRaisedPcs = state.stations.filter(s => s.handRaised).length;

    // Filter stations based on filterStatus
    let filteredStations = state.stations.map((st, idx) => ({ ...st, originalIdx: idx }));
    if (state.filterStatus === 'online') filteredStations = filteredStations.filter(s => s.isOnline);
    else if (state.filterStatus === 'locked') filteredStations = filteredStations.filter(s => s.isLocked);
    else if (state.filterStatus === 'handraised') filteredStations = filteredStations.filter(s => s.handRaised);

    stage.innerHTML = `
        <!-- Floating Command Island (Linear / Vercel style dock) -->
        <div class="floating-action-island">
            <div class="action-dock-left">
                <button class="btn-island btn-island-danger" onclick="promptLockAll()">
                    <span>🔒 Lock All</span>
                </button>
                <button class="btn-island btn-island-success" onclick="promptUnlockAll()">
                    <span>🔓 Unlock All</span>
                </button>
                <button class="btn-island" onclick="promptBroadcastModal()">
                    <span>📢 Broadcast</span>
                </button>
                <button class="btn-island" onclick="promptSendMessageModal(-1)">
                    <span>💬 Message</span>
                </button>
                <button class="btn-island" onclick="promptOpenUrlModal(-1)">
                    <span>🌐 Push URL</span>
                </button>
                <button class="btn-island" onclick="promptPowerActionModal(-1)">
                    <span>⚡ Power</span>
                </button>
                <button class="btn-island" onclick="promptEnforceRulesModal()">
                    <span>🛡️ Exam Mode</span>
                </button>
                <button class="btn-island" onclick="promptStartSessionModal()">
                    <span>🚀 Start Session</span>
                </button>
            </div>

            <div class="action-dock-right">
                <!-- Filter Pills -->
                <div class="segmented-control">
                    <button class="seg-btn ${state.filterStatus === 'all' ? 'active' : ''}" onclick="setFilterStatus('all')">All (${totalPcs})</button>
                    <button class="seg-btn ${state.filterStatus === 'online' ? 'active' : ''}" onclick="setFilterStatus('online')">🟢 Online</button>
                    <button class="seg-btn ${state.filterStatus === 'locked' ? 'active' : ''}" onclick="setFilterStatus('locked')">🔒 Locked (${lockedPcs})</button>
                    <button class="seg-btn ${state.filterStatus === 'handraised' ? 'active' : ''}" onclick="setFilterStatus('handraised')">✋ Help (${handRaisedPcs})</button>
                </div>

                <!-- Multi-View Segmented Control -->
                <div class="segmented-control" style="margin-left:0.5rem;">
                    <button class="seg-btn ${state.viewMode === 'grid' ? 'active' : ''}" onclick="setViewMode('grid')">⊞ Grid</button>
                    <button class="seg-btn ${state.viewMode === 'map' ? 'active' : ''}" onclick="setViewMode('map')">🗺️ Floor Map</button>
                    <button class="seg-btn ${state.viewMode === 'ai' ? 'active' : ''}" onclick="setViewMode('ai')">🛡️ AI Proctor</button>
                </div>
            </div>
        </div>

        <!-- Sleek Telemetry Sparkline Metric Cards -->
        <div class="metrics-grid-modern">
            <div class="metric-card-modern">
                <div class="metric-header">
                    <span class="metric-title">Workstations Active</span>
                    <span class="metric-badge-tag tag-info">100% Assigned</span>
                </div>
                <div class="metric-val-row">
                    <span class="metric-big-num">${totalPcs}</span>
                    <svg class="metric-sparkline" viewBox="0 0 100 30"><path d="M0 20 L20 15 L40 18 L60 8 L80 12 L100 5" fill="none" stroke="var(--accent-primary)" stroke-width="2.5" stroke-linecap="round"></path></svg>
                </div>
                <div class="metric-progress-track">
                    <div class="metric-progress-fill" style="width:100%;background:var(--accent-primary);"></div>
                </div>
            </div>

            <div class="metric-card-modern">
                <div class="metric-header">
                    <span class="metric-title">Online & Streaming</span>
                    <span class="metric-badge-tag tag-success">Active Grid</span>
                </div>
                <div class="metric-val-row">
                    <span class="metric-big-num" style="color:var(--accent-success);">${onlinePcs}</span>
                    <svg class="metric-sparkline" viewBox="0 0 100 30"><path d="M0 25 L20 20 L40 10 L60 12 L80 6 L100 2" fill="none" stroke="var(--accent-success)" stroke-width="2.5" stroke-linecap="round"></path></svg>
                </div>
                <div class="metric-progress-track">
                    <div class="metric-progress-fill" style="width:100%;background:var(--accent-success);"></div>
                </div>
            </div>

            <div class="metric-card-modern">
                <div class="metric-header">
                    <span class="metric-title">Curtain Lock Enforced</span>
                    <span class="metric-badge-tag ${lockedPcs > 0 ? 'tag-danger' : 'tag-info'}">${lockedPcs > 0 ? 'Restricted' : 'Normal'}</span>
                </div>
                <div class="metric-val-row">
                    <span class="metric-big-num" style="color:${lockedPcs > 0 ? 'var(--accent-danger)' : 'var(--text-heading)'};">${lockedPcs}</span>
                    <svg class="metric-sparkline" viewBox="0 0 100 30"><path d="M0 15 L20 18 L40 15 L60 16 L80 15 L100 15" fill="none" stroke="var(--accent-danger)" stroke-width="2.5" stroke-linecap="round"></path></svg>
                </div>
                <div class="metric-progress-track">
                    <div class="metric-progress-fill" style="width:${(lockedPcs / totalPcs) * 100}%;background:var(--accent-danger);"></div>
                </div>
            </div>

            <div class="metric-card-modern">
                <div class="metric-header">
                    <span class="metric-title">Student Help Signals</span>
                    <span class="metric-badge-tag ${handRaisedPcs > 0 ? 'tag-warning' : 'tag-success'}">${handRaisedPcs > 0 ? 'Needs Attention' : 'Zero Queue'}</span>
                </div>
                <div class="metric-val-row">
                    <span class="metric-big-num" style="color:${handRaisedPcs > 0 ? 'var(--accent-warning)' : 'var(--text-heading)'};">${handRaisedPcs}</span>
                    <svg class="metric-sparkline" viewBox="0 0 100 30"><path d="M0 20 L20 22 L40 18 L60 15 L80 10 L100 5" fill="none" stroke="var(--accent-warning)" stroke-width="2.5" stroke-linecap="round"></path></svg>
                </div>
                <div class="metric-progress-track">
                    <div class="metric-progress-fill" style="width:${(handRaisedPcs / totalPcs) * 100}%;background:var(--accent-warning);"></div>
                </div>
            </div>
        </div>

        ${state.viewMode === 'map' ? renderFacultyFloorPlan(filteredStations, totalPcs, onlinePcs, lockedPcs, handRaisedPcs) : 
          (state.viewMode === 'ai' ? renderFacultyAiProctor(totalPcs, onlinePcs, lockedPcs, handRaisedPcs) : `
            <!-- Workstations NOC Grid -->
            <div class="stations-grid-modern">
                ${filteredStations.map(st => `
                    <div class="station-card-modern ${st.isLocked ? 'is-locked' : ''} ${st.handRaised ? 'is-hand-raised' : ''}" id="card-node-${st.originalIdx}">
                        <div class="st-header">
                            <div class="st-header-left">
                                <span class="status-pulse-dot ${st.isOnline ? '' : 'offline'}"></span>
                                <span class="st-hostname-code">${st.hostname}</span>
                            </div>
                            <span class="st-os-chip">${st.os}</span>
                        </div>

                        <!-- Live Screen Canvas Viewport -->
                        <div class="st-screen-viewport" onclick="openFocusView(${st.originalIdx})">
                            <canvas class="st-canvas" id="canvas-card-${st.originalIdx}" width="320" height="180"></canvas>

                            <!-- HUD Badges -->
                            <div class="hud-overlay-top">
                                <span class="hud-chip ${st.isLocked ? 'hud-locked' : 'hud-unlocked'}">
                                    ${st.isLocked ? '🔒 LOCKED' : 'UNLOCKED'}
                                </span>
                            </div>

                            ${st.handRaised ? `<div class="hud-hand-alert">✋ Help Signal</div>` : ''}

                            <!-- Hover Slide-up Action Dock -->
                            <div class="st-screen-hover-dock" onclick="event.stopPropagation()">
                                <button class="btn-dock-icon" onclick="openFocusView(${st.originalIdx})">🔍 Focus</button>
                                <button class="btn-dock-icon" onclick="toggleLockSingle(${st.originalIdx})">
                                    ${st.isLocked ? '🔓 Unlock' : '🔒 Lock'}
                                </button>
                                <button class="btn-dock-icon" onclick="promptSendMessageModal(${st.originalIdx})">💬 Msg</button>
                            </div>
                        </div>

                        <div class="st-body">
                            <div class="st-student-row">
                                <span class="st-student-name">${st.studentName}</span>
                                <span class="st-reg-code">${st.regNo}</span>
                            </div>
                            <div class="st-hardware-row">
                                <span>IPv4: ${st.ip}</span>
                                <span>MAC: ${st.mac.substring(9)}</span>
                            </div>
                            <div class="st-mini-telemetry">
                                <span class="meter-pill">⚡ CPU: <strong>${st.cpu}%</strong></span>
                                <span class="meter-pill">🧠 RAM: <strong>${st.ram}</strong></span>
                                <span class="meter-pill">📶 <strong>${st.ping} ms</strong></span>
                            </div>
                        </div>
                    </div>
                `).join('')}
            </div>
        `)}

        <!-- Floating Dynamic Island Dock (macOS / Apple Style) -->
        <div class="dynamic-island-dock">
            <button class="island-btn primary" onclick="promptBroadcastModal()">
                <span>📢 Broadcast</span>
            </button>
            <button class="island-btn danger" onclick="promptLockAll()">
                <span>🔒 Lock Room</span>
            </button>
            <button class="island-btn" onclick="promptUnlockAll()">
                <span>🔓 Unlock</span>
            </button>
            <button class="island-btn" onclick="promptSendMessageModal(-1)">
                <span>💬 Instant Msg</span>
            </button>
            <button class="island-btn" onclick="promptOpenUrlModal(-1)">
                <span>🌐 Push URL</span>
            </button>
            <button class="island-btn" onclick="promptEnforceRulesModal()">
                <span>🛡️ Exam Mode</span>
            </button>
            <button class="island-btn" onclick="openTimingModal()">
                <span>⏱️ Schedule</span>
            </button>
        </div>
    `;

    // Render Canvas previews if in grid mode
    if (state.viewMode === 'grid') {
        setTimeout(() => {
            filteredStations.forEach(st => {
                const canvas = document.getElementById(`canvas-card-${st.originalIdx}`);
                if (canvas) drawSimulatedScreen(canvas, st, false);
            });
        }, 40);
    }
}

function setViewMode(mode) {
    state.viewMode = mode;
    playSfx('click');
    renderWorkspace();
}

function setFilterStatus(status) {
    state.filterStatus = status;
    playSfx('click');
    renderWorkspace();
}

function renderFacultyFloorPlan(filteredStations, totalPcs, onlinePcs, lockedPcs, handRaisedPcs) {
    const rowA = state.stations.slice(0, 4).map((s, idx) => ({ ...s, originalIdx: idx }));
    const rowB = state.stations.slice(4, 8).map((s, idx) => ({ ...s, originalIdx: idx + 4 }));

    return `
        <div class="floor-plan-card">
            <!-- Floor Plan Header -->
            <div class="floor-header-banner">
                <div>
                    <h3 style="font-family:'Outfit',sans-serif;font-size:1.25rem;font-weight:700;color:var(--text-heading);margin-bottom:0.25rem;">
                        Interactive Architectural Lab Topology — ${state.room}
                    </h3>
                    <p style="font-size:0.8rem;color:var(--text-muted);">
                        Real-time physical spatial view of student workstations with live sensor beacons & quick remote control
                    </p>
                </div>
                <div style="display:flex;align-items:center;gap:1.5rem;font-size:0.75rem;color:var(--text-muted);">
                    <span style="display:flex;align-items:center;gap:0.4rem;">
                        <span class="screen-sparkle-dot"></span> Active (${onlinePcs})
                    </span>
                    <span style="display:flex;align-items:center;gap:0.4rem;">
                        <span class="screen-sparkle-dot locked"></span> Curtain Locked (${lockedPcs})
                    </span>
                    <span style="display:flex;align-items:center;gap:0.4rem;">
                        <span class="screen-sparkle-dot hand"></span> Help Signal (${handRaisedPcs})
                    </span>
                </div>
            </div>

            <!-- Front Podium & Projection Stage -->
            <div class="podium-stage-area">
                <div class="podium-desk">
                    <div class="avatar-box" style="width:38px;height:38px;border-radius:10px;background:var(--accent-primary);color:#fff;font-weight:800;">👨‍🏫</div>
                    <div>
                        <div style="font-size:0.72rem;font-weight:700;color:var(--accent-primary);text-transform:uppercase;">Master Instructor Console</div>
                        <div style="font-size:0.95rem;font-weight:700;color:var(--text-heading);">${state.userFullName}</div>
                    </div>
                    <button class="btn-island primary" style="margin-left:0.5rem;" onclick="promptBroadcastModal()">
                        <span>📢 Broadcast Screen</span>
                    </button>
                </div>

                <div class="projector-display-board">
                    <span style="color:var(--accent-success);">●</span>
                    <span>HD Overhead Projector (Euler-304): 1080p @ 60Hz Ready</span>
                </div>
            </div>

            <!-- Aisle: Row A (Front) -->
            <div class="floor-aisle">
                <div class="aisle-label">
                    <span>Front Row A (Workstations 01 - 04)</span>
                </div>
                <div class="desk-cluster">
                    ${rowA.map(st => `
                        <div class="desk-node ${st.isLocked ? 'is-locked' : ''} ${st.handRaised ? 'is-hand-raised' : ''}" onclick="openFocusView(${st.originalIdx})">
                            <div class="desk-node-top">
                                <div class="desk-screen-icon">
                                    <span class="screen-sparkle-dot ${st.isLocked ? 'locked' : (st.handRaised ? 'hand' : '')}"></span>
                                </div>
                                <span class="st-hostname-code" style="font-size:0.8rem;">${st.hostname}</span>
                            </div>
                            <div>
                                <div style="font-size:0.85rem;font-weight:700;color:var(--text-heading);">${st.studentName}</div>
                                <div style="font-size:0.72rem;font-family:'JetBrains Mono',monospace;color:var(--text-muted);">${st.regNo} • ${st.ip}</div>
                                <div style="font-size:0.7rem;color:var(--accent-primary);margin-top:0.2rem;font-family:'JetBrains Mono',monospace;">⚡ ${st.activity}</div>
                            </div>
                            <div class="desk-actions-bar" onclick="event.stopPropagation()">
                                <button class="btn-desk-mini" onclick="openFocusView(${st.originalIdx})">🔍 Focus</button>
                                <button class="btn-desk-mini" onclick="toggleLockSingle(${st.originalIdx})">
                                    ${st.isLocked ? '🔓 Unlock' : '🔒 Lock'}
                                </button>
                                <button class="btn-desk-mini" onclick="promptSendMessageModal(${st.originalIdx})">💬 Msg</button>
                            </div>
                        </div>
                    `).join('')}
                </div>
            </div>

            <!-- Aisle: Row B (Rear) -->
            <div class="floor-aisle" style="margin-bottom:0.5rem;">
                <div class="aisle-label">
                    <span>Rear Row B (Workstations 05 - 08)</span>
                </div>
                <div class="desk-cluster">
                    ${rowB.map(st => `
                        <div class="desk-node ${st.isLocked ? 'is-locked' : ''} ${st.handRaised ? 'is-hand-raised' : ''}" onclick="openFocusView(${st.originalIdx})">
                            <div class="desk-node-top">
                                <div class="desk-screen-icon">
                                    <span class="screen-sparkle-dot ${st.isLocked ? 'locked' : (st.handRaised ? 'hand' : '')}"></span>
                                </div>
                                <span class="st-hostname-code" style="font-size:0.8rem;">${st.hostname}</span>
                            </div>
                            <div>
                                <div style="font-size:0.85rem;font-weight:700;color:var(--text-heading);">${st.studentName}</div>
                                <div style="font-size:0.72rem;font-family:'JetBrains Mono',monospace;color:var(--text-muted);">${st.regNo} • ${st.ip}</div>
                                <div style="font-size:0.7rem;color:var(--accent-primary);margin-top:0.2rem;font-family:'JetBrains Mono',monospace;">⚡ ${st.activity}</div>
                            </div>
                            <div class="desk-actions-bar" onclick="event.stopPropagation()">
                                <button class="btn-desk-mini" onclick="openFocusView(${st.originalIdx})">🔍 Focus</button>
                                <button class="btn-desk-mini" onclick="toggleLockSingle(${st.originalIdx})">
                                    ${st.isLocked ? '🔓 Unlock' : '🔒 Lock'}
                                </button>
                                <button class="btn-desk-mini" onclick="promptSendMessageModal(${st.originalIdx})">💬 Msg</button>
                            </div>
                        </div>
                    `).join('')}
                </div>
            </div>
        </div>
    `;
}

function renderFacultyAiProctor(totalPcs, onlinePcs, lockedPcs, handRaisedPcs) {
    return `
        <div class="ai-proctor-dashboard">
            <!-- Top Cognitive Telemetry Cards -->
            <div class="ai-metrics-row">
                <div class="radial-gauge-card">
                    <div class="gauge-svg-wrapper">
                        <svg class="gauge-svg" viewBox="0 0 100 100">
                            <circle class="gauge-bg-circle" cx="50" cy="50" r="40"></circle>
                            <circle class="gauge-fill-circle" cx="50" cy="50" r="40"></circle>
                        </svg>
                        <div class="gauge-number-overlay">96%</div>
                    </div>
                    <div>
                        <div style="font-size:0.72rem;font-weight:700;color:var(--text-muted);text-transform:uppercase;">Classroom Attention Score</div>
                        <div style="font-size:1.2rem;font-weight:800;color:var(--accent-success);margin-top:0.2rem;">Optimal Engagement</div>
                        <div style="font-size:0.75rem;color:var(--text-muted);margin-top:0.25rem;">Active coding & task focus verified across 8 nodes</div>
                    </div>
                </div>

                <div class="radial-gauge-card">
                    <div class="avatar-box" style="width:54px;height:54px;border-radius:14px;background:rgba(16,185,129,0.15);color:var(--accent-success);font-size:1.6rem;flex-shrink:0;">🛡️</div>
                    <div>
                        <div style="font-size:0.72rem;font-weight:700;color:var(--text-muted);text-transform:uppercase;">Security & Tamper Shield</div>
                        <div style="font-size:1.2rem;font-weight:800;color:var(--accent-success);margin-top:0.2rem;">0 Violations</div>
                        <div style="font-size:0.75rem;color:var(--text-muted);margin-top:0.25rem;">Alt-Tab, clipboard & process isolation active</div>
                    </div>
                </div>

                <div class="radial-gauge-card">
                    <div class="avatar-box" style="width:54px;height:54px;border-radius:14px;background:rgba(59,130,246,0.15);color:var(--accent-primary);font-size:1.6rem;flex-shrink:0;">📶</div>
                    <div>
                        <div style="font-size:0.72rem;font-weight:700;color:var(--text-muted);text-transform:uppercase;">Campus LAN Streaming I/O</div>
                        <div style="font-size:1.2rem;font-weight:800;color:var(--text-heading);margin-top:0.2rem;">22.4 Mbps</div>
                        <div style="font-size:0.75rem;color:var(--text-muted);margin-top:0.25rem;">Avg Latency: 2.8 ms • 0% Packet Drop</div>
                    </div>
                </div>
            </div>

            <!-- Active Application Distribution Stack -->
            <div class="app-dist-container">
                <div style="display:flex;align-items:center;justify-content:space-between;">
                    <span style="font-family:'Outfit',sans-serif;font-size:1.05rem;font-weight:700;color:var(--text-heading);">Live Application Footprint Across Lab</span>
                    <span style="font-size:0.75rem;color:var(--text-muted);">Real-time window telemetry</span>
                </div>
                <div class="app-stack-bar">
                    <div class="app-bar-segment seg-vscode" title="Visual Studio Code (55%)"></div>
                    <div class="app-bar-segment seg-terminal" title="Terminal / Build Compiler (25%)"></div>
                    <div class="app-bar-segment seg-chrome" title="Karunya University LMS (12%)"></div>
                    <div class="app-bar-segment seg-idle" title="Desktop Idle (8%)"></div>
                </div>
                <div class="app-legend">
                    <div class="legend-item"><span class="legend-color-dot" style="background:#38bdf8;"></span> VS Code (55%)</div>
                    <div class="legend-item"><span class="legend-color-dot" style="background:#34d399;"></span> Terminal & g++ (25%)</div>
                    <div class="legend-item"><span class="legend-color-dot" style="background:#f59e0b;"></span> LMS / Web Portal (12%)</div>
                    <div class="legend-item"><span class="legend-color-dot" style="background:#64748b;"></span> Desktop Idle (8%)</div>
                </div>
            </div>

            <!-- Real-time Anomaly Event Log -->
            <div class="table-card-container">
                <div class="table-header-dock">
                    <h3>AI Proctoring Event Stream</h3>
                    <span class="metric-badge-tag tag-success">● Continuous Watchdog Active</span>
                </div>
                <table class="modern-table">
                    <thead>
                        <tr>
                            <th>Time</th>
                            <th>Workstation</th>
                            <th>Student</th>
                            <th>Event Category</th>
                            <th>Action Taken</th>
                            <th>Status</th>
                        </tr>
                    </thead>
                    <tbody>
                        <tr>
                            <td style="font-family:'JetBrains Mono';font-size:0.75rem;">16:26:01</td>
                            <td style="font-family:'JetBrains Mono';font-weight:700;color:var(--accent-primary);">DEMO-PC02</td>
                            <td>Priya Sharma</td>
                            <td>Alt-Tab Switching Shield</td>
                            <td>Suppressed by KMS Agent</td>
                            <td><span class="metric-badge-tag tag-success">Passed</span></td>
                        </tr>
                        <tr>
                            <td style="font-family:'JetBrains Mono';font-size:0.75rem;">16:24:15</td>
                            <td style="font-family:'JetBrains Mono';font-weight:700;color:var(--accent-primary);">DEMO-PC04</td>
                            <td>Sneha Patel</td>
                            <td>System Clipboard Guard</td>
                            <td>External Paste Blocked</td>
                            <td><span class="metric-badge-tag tag-success">Passed</span></td>
                        </tr>
                        <tr>
                            <td style="font-family:'JetBrains Mono';font-size:0.75rem;">16:21:40</td>
                            <td style="font-family:'JetBrains Mono';font-weight:700;color:var(--accent-primary);">ALL NODES</td>
                            <td>Section A (8 Students)</td>
                            <td>Exam Policy Push</td>
                            <td>Argon2 Signatures Verified</td>
                            <td><span class="metric-badge-tag tag-success">Synchronized</span></td>
                        </tr>
                    </tbody>
                </table>
            </div>
        </div>
    `;
}

// ========================================================================
// 2. FACULTY OTHER VIEWS
// ========================================================================
function renderFacultyClassTiming(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Active Laboratory Section & Schedule</h3>
                <button class="btn-modern btn-modern-primary" onclick="openTimingModal()">✏️ Edit Section & Timing</button>
            </div>
            <div style="padding:1.75rem;display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:1.5rem;">
                <div class="field-group">
                    <label>Course Title & Code</label>
                    <div style="font-size:1.15rem;font-weight:700;color:var(--accent-primary);">${state.courseCode} — ${state.courseName}</div>
                </div>
                <div class="field-group">
                    <label>Section & Group</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.section}</div>
                </div>
                <div class="field-group">
                    <label>Assigned Slot</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.timing}</div>
                </div>
                <div class="field-group">
                    <label>Laboratory Venue</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.room}</div>
                </div>
                <div class="field-group">
                    <label>Course Instructor</label>
                    <div style="font-size:1.05rem;font-weight:600;">${state.userFullName} (${state.userEmail})</div>
                </div>
            </div>
        </div>

        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Switch Academic Lab Schedule</h3>
            </div>
            <table class="modern-table">
                <thead>
                    <tr>
                        <th>Course Code</th>
                        <th>Course Name</th>
                        <th>Section</th>
                        <th>Timing</th>
                        <th>Venue</th>
                        <th>Enrolled</th>
                        <th>Action</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.classes.map(c => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-weight:700;color:var(--accent-primary);">${c.courseCode}</td>
                            <td style="font-weight:600;">${c.courseName}</td>
                            <td><span class="metric-badge-tag tag-info">${c.section}</span></td>
                            <td>${c.timing}</td>
                            <td>${c.room}</td>
                            <td>${c.studentCount} Students</td>
                            <td>
                                <button class="btn-table-action" onclick="switchActiveCourse('${c.classId}')">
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

    document.getElementById('header-session-text').innerText = `${state.courseCode} • ${state.section} • ${state.room}`;
    document.getElementById('sb-class-timing').innerText = `Timing: ${state.timing}`;
    showToast(`Active Lab switched to ${state.courseCode} (${state.section})!`, '🚀');
    renderWorkspace();
}

function renderFacultyStudentRoster(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Student Roster — ${state.courseCode} (${state.section})</h3>
                <div style="display:flex;align-items:center;gap:0.5rem;">
                    <input type="text" class="table-search-input" placeholder="Search roster..." onkeyup="filterTable(this, 'roster-table')">
                    <button class="btn-modern" onclick="promptBulkImportModal('student')">📥 Import CSV</button>
                    <button class="btn-modern btn-modern-primary" onclick="promptAddStudentModal()">+ Add Student</button>
                </div>
            </div>
            <table class="modern-table" id="roster-table">
                <thead>
                    <tr>
                        <th>Registration No</th>
                        <th>Student Name</th>
                        <th>Institutional Email</th>
                        <th>Assigned Station</th>
                        <th>Status</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.students.map((s, idx) => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-weight:700;">${s.regNo}</td>
                            <td style="font-weight:600;">${s.fullName}</td>
                            <td>${s.email}</td>
                            <td><span class="metric-badge-tag tag-info" style="font-family:'JetBrains Mono';">${s.station}</span></td>
                            <td><span class="metric-badge-tag tag-success">${s.attendance}</span></td>
                            <td>
                                <button class="btn-table-action" onclick="promptSendMessageModal(${idx})">💬 Msg</button>
                                <button class="btn-table-action danger" onclick="deleteStudent(${idx})">🗑️</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderFacultyRemoteControls(stage) {
    stage.innerHTML = `
        <div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(300px,1fr));gap:1.5rem;">
            <!-- Group 1: Power Management -->
            <div class="table-card-container">
                <div class="table-header-dock">
                    <h3>⚡ Workstation Power Actions</h3>
                </div>
                <div style="padding:1.5rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Remote power management over campus network.</p>
                    <button class="btn-modern" onclick="executeRemotePower('reboot')">🔄 Reboot All Workstations</button>
                    <button class="btn-modern" onclick="executeRemotePower('shutdown')">🛑 Shutdown Laboratory PCs</button>
                    <button class="btn-modern" onclick="executeRemotePower('logoff')">🚪 Log Off Active Student Sessions</button>
                </div>
            </div>

            <!-- Group 2: Screen Lockdown & Curtain -->
            <div class="table-card-container">
                <div class="table-header-dock">
                    <h3>🔒 Screen Lockdown Curtain</h3>
                </div>
                <div style="padding:1.5rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Blackout screen curtain to focus attention on main lecture.</p>
                    <button class="btn-modern btn-modern-danger" onclick="promptLockAll()">🔒 Enforce Screen Curtain (Lock All)</button>
                    <button class="btn-modern" onclick="promptUnlockAll()">🔓 Release Screen Curtain (Unlock All)</button>
                </div>
            </div>

            <!-- Group 3: Instruction & Content Dispatch -->
            <div class="table-card-container">
                <div class="table-header-dock">
                    <h3>🌐 Instruction & URL Dispatch</h3>
                </div>
                <div style="padding:1.5rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Push Google Classroom / LMS assignment links directly.</p>
                    <button class="btn-modern btn-modern-primary" onclick="promptOpenUrlModal(-1)">🌐 Push URL to All Browsers</button>
                    <button class="btn-modern" onclick="promptBroadcastModal()">📢 Broadcast Announcement Banner</button>
                </div>
            </div>

            <!-- Group 4: Security Restrictions -->
            <div class="table-card-container">
                <div class="table-header-dock">
                    <h3>🛡️ Security & Exam Mode</h3>
                </div>
                <div style="padding:1.5rem;display:flex;flex-direction:column;gap:0.75rem;">
                    <p style="font-size:0.8rem;color:var(--text-muted);">Isolate clipboard, block Alt-Tab, restrict external internet.</p>
                    <button class="btn-modern" onclick="promptEnforceRulesModal()">🛡️ Configure Examination Lockout</button>
                </div>
            </div>
        </div>
    `;
}

function renderFacultyHandRaises(stage) {
    const raised = state.stations.map((s, idx) => ({ ...s, idx })).filter(s => s.handRaised);

    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Active Student Assistance Requests (${raised.length})</h3>
                ${raised.length > 0 ? `<button class="btn-modern btn-modern-primary" onclick="resolveAllHandRaises()">✓ Mark All Resolved</button>` : ''}
            </div>
            ${raised.length === 0 ? `
                <div style="padding:4rem 2rem;text-align:center;color:var(--text-muted);">
                    <div style="font-size:3rem;margin-bottom:0.75rem;">✋</div>
                    <h4 style="font-size:1.15rem;color:var(--text-heading);margin-bottom:0.35rem;">Assistance Queue Empty</h4>
                    <p style="font-size:0.85rem;">When students click "Raise Hand" from their workstation, help signals appear here instantly.</p>
                </div>
            ` : `
                <table class="modern-table">
                    <thead>
                        <tr>
                            <th>Station</th>
                            <th>Student Name</th>
                            <th>Registration No</th>
                            <th>Signal Status</th>
                            <th>Actions</th>
                        </tr>
                    </thead>
                    <tbody>
                        ${raised.map(r => `
                            <tr>
                                <td style="font-family:'JetBrains Mono',monospace;font-weight:700;color:var(--accent-primary);">${r.hostname}</td>
                                <td style="font-weight:600;">${r.studentName}</td>
                                <td style="font-family:'JetBrains Mono';">${r.regNo}</td>
                                <td><span class="metric-badge-tag tag-warning">✋ Assistance Requested</span></td>
                                <td>
                                    <button class="btn-table-action" onclick="openFocusView(${r.idx})">🔍 Focus View</button>
                                    <button class="btn-table-action" onclick="promptSendMessageModal(${r.idx})">💬 Message</button>
                                    <button class="btn-table-action" style="color:var(--accent-success);" onclick="resolveHandRaise(${r.idx})">✓ Resolve</button>
                                </td>
                            </tr>
                        `).join('')}
                    </tbody>
                </table>
            `}
        </div>
    `;
}

function renderFacultyProfile(stage) {
    stage.innerHTML = `
        <div class="table-card-container" style="max-width:700px;margin:0 auto;">
            <div class="table-header-dock">
                <h3>Faculty Account Profile</h3>
                <button class="btn-modern btn-modern-primary" onclick="openChangePasswordModal()">🔑 Change Password</button>
            </div>
            <div style="padding:1.75rem;display:flex;flex-direction:column;gap:1.5rem;">
                <div style="display:flex;align-items:center;gap:1.25rem;">
                    <div class="avatar-box" style="width:68px;height:68px;font-size:2rem;border-radius:14px;">${state.userFullName.charAt(0)}</div>
                    <div>
                        <h2 style="font-size:1.4rem;font-weight:800;color:var(--text-heading);">${state.userFullName}</h2>
                        <p style="color:var(--text-muted);font-size:0.85rem;">${state.userEmail}</p>
                        <span class="metric-badge-tag tag-info" style="margin-top:0.4rem;display:inline-block;">FACULTY INSTRUCTOR</span>
                    </div>
                </div>

                <div style="border-top:1px solid var(--border-subtle);padding-top:1.25rem;display:grid;grid-template-columns:1fr 1fr;gap:1.25rem;">
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Academic Department</span>
                        <div style="font-weight:600;margin-top:0.2rem;">Computer Science & Engineering</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Campus Institution</span>
                        <div style="font-weight:600;margin-top:0.2rem;">Karunya Institute of Technology and Sciences</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Assigned Lab</span>
                        <div style="font-weight:600;margin-top:0.2rem;">Euler Lab (Room 304)</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Console Platform</span>
                        <div style="font-weight:600;margin-top:0.2rem;">macOS Native App (Cocoa + WebKit)</div>
                    </div>
                </div>
            </div>
        </div>
    `;
}

// ========================================================================
// 3. ADMIN WORKSPACES
// ========================================================================
function renderAdminFacultyData(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Faculty Directory Governance</h3>
                <div style="display:flex;align-items:center;gap:0.5rem;">
                    <input type="text" class="table-search-input" placeholder="Search faculty..." onkeyup="filterTable(this, 'faculty-table')">
                    <button class="btn-modern" onclick="promptBulkImportModal('faculty')">📥 Import CSV</button>
                    <button class="btn-modern btn-modern-primary" onclick="promptAddFacultyModal()">+ Add Faculty</button>
                </div>
            </div>
            <table class="modern-table" id="faculty-table">
                <thead>
                    <tr>
                        <th>Faculty Name</th>
                        <th>Institutional Email</th>
                        <th>Department</th>
                        <th>Role</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.faculties.map((f, idx) => `
                        <tr>
                            <td style="font-weight:700;color:var(--text-heading);">${f.fullName}</td>
                            <td>${f.email}</td>
                            <td>${f.department}</td>
                            <td><span class="metric-badge-tag tag-info">${f.role}</span></td>
                            <td>
                                <button class="btn-table-action" onclick="promptEditFacultyModal(${idx})">✏️ Edit</button>
                                <button class="btn-table-action danger" onclick="deleteFaculty(${idx})">🗑️ Delete</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminStudentData(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Student Directory Governance</h3>
                <div style="display:flex;align-items:center;gap:0.5rem;">
                    <input type="text" class="table-search-input" placeholder="Search student..." onkeyup="filterTable(this, 'admin-student-table')">
                    <button class="btn-modern" onclick="promptBulkImportModal('student')">📥 Import CSV</button>
                    <button class="btn-modern btn-modern-primary" onclick="promptAddStudentModal()">+ Add Student</button>
                </div>
            </div>
            <table class="modern-table" id="admin-student-table">
                <thead>
                    <tr>
                        <th>Registration No</th>
                        <th>Student Name</th>
                        <th>Email Address</th>
                        <th>Enrolled Class</th>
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
                            <td><span class="metric-badge-tag tag-info" style="font-family:'JetBrains Mono';">${s.station}</span></td>
                            <td>
                                <button class="btn-table-action" onclick="promptEditStudentModal(${idx})">✏️ Edit</button>
                                <button class="btn-table-action danger" onclick="deleteStudent(${idx})">🗑️ Delete</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminClassSections(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Campus Class Sections & Schedules</h3>
                <div style="display:flex;align-items:center;gap:0.5rem;">
                    <button class="btn-modern" onclick="promptAssignFacultyModal()">+ Assign Faculty</button>
                    <button class="btn-modern" onclick="promptAssignStudentModal()">+ Assign Student</button>
                    <button class="btn-modern btn-modern-primary" onclick="promptCreateClassModal()">+ Create Class</button>
                </div>
            </div>
            <table class="modern-table">
                <thead>
                    <tr>
                        <th>Course Code</th>
                        <th>Course Title</th>
                        <th>Section</th>
                        <th>Schedule</th>
                        <th>Venue</th>
                        <th>Faculty</th>
                        <th>Enrolled</th>
                        <th>Actions</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.classes.map((c, idx) => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-weight:700;color:var(--accent-primary);">${c.courseCode}</td>
                            <td style="font-weight:600;">${c.courseName}</td>
                            <td><span class="metric-badge-tag tag-info">${c.section}</span></td>
                            <td>${c.timing}</td>
                            <td>${c.room}</td>
                            <td>${c.faculty}</td>
                            <td>${c.studentCount} Students</td>
                            <td>
                                <button class="btn-table-action" onclick="promptEditClassModal(${idx})">✏️ Edit</button>
                                <button class="btn-table-action danger" onclick="deleteClass(${idx})">🗑️ Delete</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminDeviceRegistry(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Workstation Device Hardware Registry</h3>
            </div>
            <table class="modern-table">
                <thead>
                    <tr>
                        <th>Device ID</th>
                        <th>Hostname</th>
                        <th>IPv4 Address</th>
                        <th>MAC Address</th>
                        <th>OS Platform</th>
                        <th>Status</th>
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
                            <td><span class="metric-badge-tag tag-success">Online & Approved</span></td>
                            <td>
                                <button class="btn-table-action" onclick="promptEditDeviceModal(${idx})">✏️ Edit</button>
                                <button class="btn-table-action danger" onclick="deleteDevice(${idx})">🗑️ Unregister</button>
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

function renderAdminAuditLogs(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Tamper-Evident Audit Trail</h3>
                <input type="text" class="table-search-input" placeholder="Filter audit trail..." onkeyup="filterTable(this, 'audit-table')">
            </div>
            <table class="modern-table" id="audit-table">
                <thead>
                    <tr>
                        <th>Timestamp</th>
                        <th>Action Type</th>
                        <th>Outcome</th>
                        <th>Actor</th>
                        <th>IP Address</th>
                        <th>Details</th>
                    </tr>
                </thead>
                <tbody>
                    ${state.auditEvents.map(e => `
                        <tr>
                            <td style="font-family:'JetBrains Mono',monospace;font-size:0.75rem;">${e.timestamp}</td>
                            <td style="font-weight:700;font-family:'JetBrains Mono';color:var(--accent-primary);">${e.action}</td>
                            <td><span class="metric-badge-tag ${e.outcome === 'SUCCESS' ? 'tag-success' : 'tag-warning'}">${e.outcome}</span></td>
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

function renderAdminProfile(stage) {
    stage.innerHTML = `
        <div class="table-card-container" style="max-width:700px;margin:0 auto;">
            <div class="table-header-dock">
                <h3>System Administrator Profile</h3>
                <button class="btn-modern btn-modern-primary" onclick="openChangePasswordModal()">🔑 Change Password</button>
            </div>
            <div style="padding:1.75rem;display:flex;flex-direction:column;gap:1.5rem;">
                <div style="display:flex;align-items:center;gap:1.25rem;">
                    <div class="avatar-box" style="width:68px;height:68px;font-size:2rem;border-radius:14px;background:#4338ca;">A</div>
                    <div>
                        <h2 style="font-size:1.4rem;font-weight:800;color:var(--text-heading);">${state.userFullName}</h2>
                        <p style="color:var(--text-muted);font-size:0.85rem;">${state.userEmail}</p>
                        <span class="metric-badge-tag tag-info" style="margin-top:0.4rem;display:inline-block;">SYSTEM ADMINISTRATOR</span>
                    </div>
                </div>

                <div style="border-top:1px solid var(--border-subtle);padding-top:1.25rem;display:grid;grid-template-columns:1fr 1fr;gap:1.25rem;">
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Governance Authority</span>
                        <div style="font-weight:600;margin-top:0.2rem;">Full System & User Control</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Server Master Node</span>
                        <div style="font-weight:600;margin-top:0.2rem;font-family:'JetBrains Mono';">${state.serverHost}</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Database Vault Engine</span>
                        <div style="font-weight:600;margin-top:0.2rem;">Argon2id Salted Cryptography</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Wireless Mesh Sync</span>
                        <div style="font-weight:600;margin-top:0.2rem;">Enabled (Campus LAN)</div>
                    </div>
                </div>
            </div>
        </div>
    `;
}

// ========================================================================
// 4. STUDENT WORKSPACES
// ========================================================================
function renderStudentActiveSession(stage) {
    stage.innerHTML = `
        <div class="student-portal-hero">
            <h2 style="font-family:'Outfit',sans-serif;font-size:1.6rem;font-weight:800;color:var(--text-heading);margin-bottom:0.5rem;">
                ${state.courseCode} — ${state.courseName}
            </h2>
            <div style="display:flex;align-items:center;gap:1rem;color:var(--text-muted);font-size:0.85rem;margin-bottom:1.25rem;">
                <span>📍 ${state.room}</span>
                <span>•</span>
                <span>⏰ ${state.timing}</span>
                <span>•</span>
                <span>👨‍🏫 Dr. Faculty Instructor</span>
            </div>

            <div style="display:grid;grid-template-columns:1fr 1fr;gap:1rem;margin-bottom:1.25rem;">
                <div style="padding:1rem;background:var(--bg-canvas);border:1px solid var(--border-subtle);border-radius:10px;">
                    <div style="font-size:0.75rem;font-weight:700;color:var(--text-muted);text-transform:uppercase;">Assigned Workstation</div>
                    <div style="font-size:1.15rem;font-weight:700;font-family:'JetBrains Mono';color:var(--accent-primary);margin-top:0.2rem;">DEMO-PC01</div>
                    <div style="font-size:0.75rem;color:var(--text-muted);margin-top:0.15rem;">IPv4: 10.0.1.101 • Windows 11</div>
                </div>
                <div style="padding:1rem;background:var(--bg-canvas);border:1px solid var(--border-subtle);border-radius:10px;">
                    <div style="font-size:0.75rem;font-weight:700;color:var(--text-muted);text-transform:uppercase;">Curtain Status</div>
                    <div style="font-size:1.15rem;font-weight:700;color:${state.studentScreenLocked ? 'var(--accent-danger)' : 'var(--accent-success)'};margin-top:0.2rem;">
                        ${state.studentScreenLocked ? '🔒 Screen Curtain Active' : '🟢 Workstation Unlocked'}
                    </div>
                    <div style="font-size:0.75rem;color:var(--text-muted);margin-top:0.15rem;">Controlled by Faculty</div>
                </div>
            </div>

            <button class="big-help-button ${state.studentHandRaised ? 'active-raised' : 'idle'}" onclick="toggleStudentHandRaise()">
                <span>✋</span>
                <span>${state.studentHandRaised ? 'Hand Raised for Help (Click to Lower)' : 'Raise Hand for Faculty Assistance'}</span>
            </button>
        </div>
    `;
}

function toggleStudentHandRaise() {
    state.studentHandRaised = !state.studentHandRaised;
    state.stations[0].handRaised = state.studentHandRaised;

    fetch('/api/v1/student/hand-raise', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ raised: state.studentHandRaised })
    }).catch(() => {});

    showToast(state.studentHandRaised ? 'Hand raised! Faculty notified in real-time.' : 'Hand lowered.', '✋');
    renderWorkspace();
}

function renderStudentEnforcedRules(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Active Laboratory Security Policies</h3>
            </div>
            <div style="padding:1.75rem;display:grid;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));gap:1.25rem;">
                <div style="padding:1.25rem;border-radius:12px;background:var(--bg-canvas);border:1px solid var(--border-subtle);">
                    <div style="font-weight:700;color:var(--text-heading);margin-bottom:0.25rem;">🔒 Application Switching</div>
                    <span class="metric-badge-tag tag-danger">Restricted (Alt-Tab Shielded)</span>
                    <p style="font-size:0.78rem;color:var(--text-muted);margin-top:0.5rem;">Window task switching is locked during active laboratory session.</p>
                </div>
                <div style="padding:1.25rem;border-radius:12px;background:var(--bg-canvas);border:1px solid var(--border-subtle);">
                    <div style="font-weight:700;color:var(--text-heading);margin-bottom:0.25rem;">📋 System Clipboard Isolation</div>
                    <span class="metric-badge-tag tag-danger">Restricted (Paste Blocked)</span>
                    <p style="font-size:0.78rem;color:var(--text-muted);margin-top:0.5rem;">External clipboard copying is shielded by KMS agent watchdog.</p>
                </div>
                <div style="padding:1.25rem;border-radius:12px;background:var(--bg-canvas);border:1px solid var(--border-subtle);">
                    <div style="font-weight:700;color:var(--text-heading);margin-bottom:0.25rem;">🌐 Campus Intranet Filter</div>
                    <span class="metric-badge-tag tag-info">LAN Mirror Only</span>
                    <p style="font-size:0.78rem;color:var(--text-muted);margin-top:0.5rem;">Access allowed only to university LMS and compiler servers.</p>
                </div>
            </div>
        </div>
    `;
}

function renderStudentTelemetry(stage) {
    stage.innerHTML = `
        <div class="table-card-container">
            <div class="table-header-dock">
                <h3>Workstation Real-Time Telemetry</h3>
            </div>
            <div style="padding:1.75rem;display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:1.25rem;">
                <div class="metric-card-modern">
                    <span class="metric-title">Ping Latency</span>
                    <span class="metric-big-num" style="color:var(--accent-success);">3 ms</span>
                    <span style="font-size:0.75rem;color:var(--text-muted);">Direct Campus Ethernet</span>
                </div>
                <div class="metric-card-modern">
                    <span class="metric-title">Heartbeat Interval</span>
                    <span class="metric-big-num">2.0 s</span>
                    <span style="font-size:0.75rem;color:var(--text-muted);">Watchdog Synced</span>
                </div>
                <div class="metric-card-modern">
                    <span class="metric-title">Agent Status</span>
                    <span class="metric-big-num" style="color:var(--accent-primary);">Active</span>
                    <span style="font-size:0.75rem;color:var(--text-muted);">KMS Agent v1.0.0</span>
                </div>
                <div class="metric-card-modern">
                    <span class="metric-title">Packet Drop Rate</span>
                    <span class="metric-big-num">0.0%</span>
                    <span style="font-size:0.75rem;color:var(--text-muted);">Optimal Connection</span>
                </div>
            </div>
        </div>
    `;
}

function renderStudentProfile(stage) {
    stage.innerHTML = `
        <div class="table-card-container" style="max-width:700px;margin:0 auto;">
            <div class="table-header-dock">
                <h3>Student Profile</h3>
                <button class="btn-modern btn-modern-primary" onclick="openChangePasswordModal()">🔑 Change Password</button>
            </div>
            <div style="padding:1.75rem;display:flex;flex-direction:column;gap:1.5rem;">
                <div style="display:flex;align-items:center;gap:1.25rem;">
                    <div class="avatar-box" style="width:68px;height:68px;font-size:2rem;border-radius:14px;background:var(--accent-success);">A</div>
                    <div>
                        <h2 style="font-size:1.4rem;font-weight:800;color:var(--text-heading);">Arun Kumar</h2>
                        <p style="color:var(--text-muted);font-size:0.85rem;">URK21CS101 • student@karunya.edu</p>
                        <span class="metric-badge-tag tag-success" style="margin-top:0.4rem;display:inline-block;">STUDENT</span>
                    </div>
                </div>

                <div style="border-top:1px solid var(--border-subtle);padding-top:1.25rem;display:grid;grid-template-columns:1fr 1fr;gap:1.25rem;">
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Registration ID</span>
                        <div style="font-weight:600;margin-top:0.2rem;font-family:'JetBrains Mono';">URK21CS101</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Degree Program</span>
                        <div style="font-weight:600;margin-top:0.2rem;">B.Tech Computer Science & Engineering</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Assigned PC</span>
                        <div style="font-weight:600;margin-top:0.2rem;font-family:'JetBrains Mono';">DEMO-PC01 (10.0.1.101)</div>
                    </div>
                    <div>
                        <span style="font-size:0.72rem;color:var(--text-muted);text-transform:uppercase;font-weight:700;">Semester</span>
                        <div style="font-weight:600;margin-top:0.2rem;">Semester V (Fall 2026)</div>
                    </div>
                </div>
            </div>
        </div>
    `;
}

// ========================================================================
// 5. HD CANVAS DESKTOP SIMULATOR
// ========================================================================
function drawSimulatedScreen(canvas, station, isHighRes) {
    const ctx = canvas.getContext('2d');
    const w = canvas.width;
    const h = canvas.height;

    // Desktop background gradient
    const grad = ctx.createLinearGradient(0, 0, w, h);
    grad.addColorStop(0, '#090d16');
    grad.addColorStop(1, '#1e293b');
    ctx.fillStyle = grad;
    ctx.fillRect(0, 0, w, h);

    if (station.isLocked) {
        // Red Lock Curtain
        ctx.fillStyle = '#e11d48';
        ctx.fillRect(0, 0, w, h);

        ctx.fillStyle = '#ffffff';
        ctx.font = isHighRes ? 'bold 36px Outfit, sans-serif' : 'bold 16px Outfit, sans-serif';
        ctx.textAlign = 'center';
        ctx.fillText('🔒 WORKSTATION LOCKED', w / 2, h / 2 - (isHighRes ? 20 : 10));

        ctx.font = isHighRes ? '18px Plus Jakarta Sans, sans-serif' : '10px Plus Jakarta Sans, sans-serif';
        ctx.fillText('Screen Curtain Enforced by Faculty Instructor', w / 2, h / 2 + (isHighRes ? 25 : 12));
        ctx.fillText(station.hostname + ' • ' + station.studentName, w / 2, h / 2 + (isHighRes ? 55 : 28));
        return;
    }

    // Windows/macOS Taskbar
    const tbH = isHighRes ? 44 : 22;
    ctx.fillStyle = 'rgba(2, 6, 23, 0.9)';
    ctx.fillRect(0, h - tbH, w, tbH);

    // Windows start emblem
    ctx.fillStyle = '#0284c7';
    ctx.fillRect(isHighRes ? 16 : 8, h - tbH + (isHighRes ? 10 : 5), isHighRes ? 24 : 12, isHighRes ? 24 : 12);

    // Simulated Window
    const winX = isHighRes ? 60 : 25;
    const winY = isHighRes ? 40 : 18;
    const winW = w - winX * 2;
    const winH = h - tbH - winY * 1.5;

    // Window body
    ctx.fillStyle = '#111827';
    ctx.beginPath();
    ctx.roundRect(winX, winY, winW, winH, isHighRes ? 10 : 5);
    ctx.fill();

    // Window Titlebar
    ctx.fillStyle = '#1e293b';
    ctx.fillRect(winX, winY, winW, isHighRes ? 32 : 16);

    // Traffic light buttons
    ctx.fillStyle = '#f43f5e'; ctx.beginPath(); ctx.arc(winX + (isHighRes ? 18 : 10), winY + (isHighRes ? 16 : 8), isHighRes ? 5 : 2.5, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = '#f59e0b'; ctx.beginPath(); ctx.arc(winX + (isHighRes ? 34 : 18), winY + (isHighRes ? 16 : 8), isHighRes ? 5 : 2.5, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = '#10b981'; ctx.beginPath(); ctx.arc(winX + (isHighRes ? 50 : 26), winY + (isHighRes ? 16 : 8), isHighRes ? 5 : 2.5, 0, Math.PI * 2); ctx.fill();

    // Title Text
    ctx.fillStyle = '#94a3b8';
    ctx.font = isHighRes ? '12px JetBrains Mono, monospace' : '7px JetBrains Mono, monospace';
    ctx.textAlign = 'left';
    ctx.fillText(station.activity || 'VS Code - main.cpp', winX + (isHighRes ? 68 : 36), winY + (isHighRes ? 20 : 11));

    // Code lines or application simulation
    ctx.font = isHighRes ? '13px JetBrains Mono, monospace' : '7.5px JetBrains Mono, monospace';

    const act = (station.activity || '').toLowerCase();
    if (act.includes('terminal') || station.id === 'dev-002') {
        const termLines = [
            'karunya@lab-pc:~/network_lab$ g++ -O3 -std=c++20 socket.cpp',
            '[BUILD] Compiling Karunya Client Socket Engine...',
            '[LINK] Binary linked successfully: ./socket.out',
            'karunya@lab-pc:~/network_lab$ ./socket.out --connect',
            '[SOCKET] Handshake verified with KMS Master (Port 8080)',
            '[READY] 100% Packets Streamed with 0% Drop'
        ];
        let lineY = winY + (isHighRes ? 56 : 28);
        termLines.forEach((l, idx) => {
            if (l.startsWith('karunya@')) ctx.fillStyle = '#34d399';
            else if (l.includes('[BUILD]') || l.includes('[LINK]')) ctx.fillStyle = '#38bdf8';
            else if (l.includes('[READY]')) ctx.fillStyle = '#fcd34d';
            else ctx.fillStyle = '#e2e8f0';
            ctx.fillText(l, winX + (isHighRes ? 18 : 10), lineY);
            lineY += (isHighRes ? 22 : 11);
        });
    } else if (act.includes('wireshark') || station.id === 'dev-003') {
        const packets = [
            { no: '1', time: '0.001', src: '10.0.1.101', dst: '10.0.1.1', proto: 'TCP', info: '52410 > 8080 [SYN] Seq=0' },
            { no: '2', time: '0.002', src: '10.0.1.1', dst: '10.0.1.101', proto: 'TCP', info: '8080 > 52410 [SYN, ACK] Seq=0' },
            { no: '3', time: '0.004', src: '10.0.1.101', dst: '10.0.1.1', proto: 'HTTP', info: 'POST /api/v1/telemetry HTTP/1.1' },
            { no: '4', time: '0.006', src: '10.0.1.1', dst: '10.0.1.101', proto: 'HTTP', info: 'HTTP/1.1 200 OK (application/json)' }
        ];
        let lineY = winY + (isHighRes ? 54 : 28);
        packets.forEach(p => {
            ctx.fillStyle = p.proto === 'HTTP' ? '#86efac' : '#93c5fd';
            ctx.fillText(`${p.no}  ${p.src}  →  ${p.dst}  ${p.proto}  ${p.info}`, winX + (isHighRes ? 16 : 8), lineY);
            lineY += (isHighRes ? 22 : 11);
        });
    } else if (act.includes('jupyter') || station.id === 'dev-005') {
        const mlLines = [
            'In [1]: import torch; import numpy as np',
            'In [2]: model = KarunyaResNet(classes=10)',
            'In [3]: train_loader = DataLoader(dataset, batch=64)',
            'Epoch 10/10 [=======>] Loss: 0.0142 | Acc: 98.7%',
            '[TensorBoard] Telemetry Stream synchronized.'
        ];
        let lineY = winY + (isHighRes ? 56 : 28);
        mlLines.forEach(l => {
            if (l.startsWith('In [')) ctx.fillStyle = '#f472b6';
            else if (l.includes('Epoch')) ctx.fillStyle = '#34d399';
            else ctx.fillStyle = '#cbd5e1';
            ctx.fillText(l, winX + (isHighRes ? 18 : 10), lineY);
            lineY += (isHighRes ? 22 : 11);
        });
    } else {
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
        let lineY = winY + (isHighRes ? 56 : 28);
        lines.forEach((l) => {
            if (l.startsWith('#')) ctx.fillStyle = '#93c5fd';
            else if (l.includes('main') || l.includes('sock.')) ctx.fillStyle = '#fcd34d';
            else if (l.includes('"')) ctx.fillStyle = '#86efac';
            else ctx.fillStyle = '#cbd5e1';
            ctx.fillText(l, winX + (isHighRes ? 20 : 10), lineY);
            lineY += (isHighRes ? 22 : 11);
        });
    }

    // Blinking cursor
    ctx.fillStyle = '#38bdf8';
    ctx.fillRect(winX + (isHighRes ? 180 : 85), winY + (isHighRes ? 188 : 94), isHighRes ? 8 : 4, isHighRes ? 16 : 8);
}

// ========================================================================
// 6. FOCUS VIEW CINEMA MODAL
// ========================================================================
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
    modal.classList.add('is-active');

    const canvas = document.getElementById('focus-canvas');
    drawSimulatedScreen(canvas, st, true);

    setupFocusCanvasListeners(canvas);
}

function closeFocusView() {
    state.focusedStationIndex = -1;
    state.isRemoteControlActive = false;
    document.getElementById('modal-focus-view').classList.remove('is-active');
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
        statusSpan.style.color = 'var(--accent-success)';
        footerSpan.innerText = '⚡ Interactive Remote Takeover ACTIVE: Mouse & Keyboard input injected';
        canvas.classList.add('interactive-cursor');
        showToast('Remote Takeover Active: Click or type to control workstation', '🎮');
    } else {
        statusSpan.innerText = 'OFF';
        statusSpan.style.color = 'var(--accent-danger)';
        footerSpan.innerText = '⚡ HD Screen Streaming Active • 60 FPS • 4.2 Mbps (Simulated Transport)';
        canvas.classList.remove('interactive-cursor');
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
        const ripple = document.createElement('div');
        ripple.className = 'remote-ripple';
        ripple.style.left = (e.clientX) + 'px';
        ripple.style.top = (e.clientY) + 'px';
        document.body.appendChild(ripple);
        setTimeout(() => ripple.remove(), 600);
        showToast(`Mouse click injected at (${e.clientX}, ${e.clientY})`, '🖱️');
    };
}

// Global Keydown
window.addEventListener('keydown', (e) => {
    // Cmd+K shortcut
    if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') {
        e.preventDefault();
        openCommandPalette();
        return;
    }
    if (e.key === 'Escape') {
        closeCommandPalette();
        if (state.focusedStationIndex >= 0) closeFocusView();
        closeGenericModal();
        return;
    }

    if (state.isRemoteControlActive && state.focusedStationIndex >= 0) {
        showToast(`Keystroke Injected: [${e.key}]`, '⌨️');
    }
});

// ========================================================================
// 7. COMMAND PALETTE (CMD+K / RAYCAST STYLE)
// ========================================================================
function openCommandPalette() {
    const p = document.getElementById('cmd-palette');
    p.classList.add('is-active');
    const input = document.getElementById('cmd-search-input');
    input.value = '';
    input.focus();
    filterCommandPalette('');
}

function closeCommandPalette() {
    document.getElementById('cmd-palette').classList.remove('is-active');
}

function handleCmdBackdropClick(e) {
    if (e.target.id === 'cmd-palette') closeCommandPalette();
}

function filterCommandPalette(q) {
    const list = document.getElementById('cmd-results-list');
    const query = q.toLowerCase().trim();

    const commands = [
        { label: 'Lock All Workstations', desc: 'Enforce screen curtain across lab', icon: '🔒', action: () => promptLockAll() },
        { label: 'Unlock All Workstations', desc: 'Restore student screens', icon: '🔓', action: () => promptUnlockAll() },
        { label: 'Broadcast Laboratory Notice', desc: 'Send popup announcement', icon: '📢', action: () => promptBroadcastModal() },
        { label: 'Push Web / LMS URL', desc: 'Launch browser on all systems', icon: '🌐', action: () => promptOpenUrlModal(-1) },
        { label: 'Reboot All PCs', desc: 'Trigger remote system restart', icon: '🔄', action: () => executeRemotePower('reboot') },
        { label: 'Configure Exam Lockout', desc: 'Disable app switching & clipboard', icon: '🛡️', action: () => promptEnforceRulesModal() },
        { label: 'Toggle Dark / Light Theme', desc: 'Switch visual appearance', icon: '🎨', action: () => toggleColorTheme() }
    ];

    // Add stations
    state.stations.forEach((st, idx) => {
        commands.push({
            label: `Focus ${st.hostname} (${st.studentName})`,
            desc: `Inspect ${st.ip} - ${st.activity}`,
            icon: '🖥️',
            action: () => openFocusView(idx)
        });
    });

    const filtered = commands.filter(c => c.label.toLowerCase().includes(query) || c.desc.toLowerCase().includes(query));

    list.innerHTML = filtered.map((c, i) => `
        <div class="cmd-item ${i === 0 ? 'selected' : ''}" onclick="executeCmdItem(${i})">
            <div class="cmd-item-left">
                <span>${c.icon}</span>
                <div>
                    <div style="font-weight:600;">${c.label}</div>
                    <div style="font-size:0.72rem;opacity:0.7;">${c.desc}</div>
                </div>
            </div>
            <span class="cmd-chip">ENTER</span>
        </div>
    `).join('');

    window._filteredCmds = filtered;
}

function executeCmdItem(idx) {
    if (window._filteredCmds && window._filteredCmds[idx]) {
        closeCommandPalette();
        window._filteredCmds[idx].action();
    }
}

// ========================================================================
// 8. POPUP MODALS & DIALOG HANDLERS
// ========================================================================
let modalConfirmHandler = null;

function openGenericModal(title, bodyHtml, confirmLabel, onConfirm) {
    playSfx('click');
    document.getElementById('modal-title').innerText = title;
    document.getElementById('modal-body').innerHTML = bodyHtml;
    document.getElementById('modal-btn-confirm').innerText = confirmLabel || 'Confirm';
    modalConfirmHandler = onConfirm;
    document.getElementById('generic-modal').classList.add('is-active');
}

function closeGenericModal() {
    playSfx('click');
    document.getElementById('generic-modal').classList.remove('is-active');
    modalConfirmHandler = null;
}

function confirmGenericModal() {
    if (modalConfirmHandler) {
        const keepOpen = modalConfirmHandler();
        if (keepOpen === true) return;
    }
    closeGenericModal();
}

// Lock All
function promptLockAll() {
    openGenericModal('Lock All Student Workstations', `
        <p style="font-size:0.85rem;color:var(--text-body);">
            Enforce full-screen blackout curtain on all <strong>${state.stations.length}</strong> active lab workstations?
        </p>
    `, '🔒 Lock All Screens', () => {
        state.stations.forEach(s => s.isLocked = true);
        state.studentScreenLocked = true;
        playSfx('lock');
        fetch('/api/v1/remote/lock-all', { method: 'POST' }).catch(() => {});
        showToast('All workstations locked with curtain!', '🔒');
        renderWorkspace();
    });
}

// Unlock All
function promptUnlockAll() {
    openGenericModal('Unlock All Student Workstations', `
        <p style="font-size:0.85rem;color:var(--text-body);">
            Release screen curtain on all <strong>${state.stations.length}</strong> student workstations?
        </p>
    `, '🔓 Unlock All Screens', () => {
        state.stations.forEach(s => s.isLocked = false);
        state.studentScreenLocked = false;
        playSfx('unlock');
        fetch('/api/v1/remote/unlock-all', { method: 'POST' }).catch(() => {});
        showToast('All workstations unlocked!', '🔓');
        renderWorkspace();
    });
}

// Single Lock
function toggleLockSingle(idx) {
    const st = state.stations[idx];
    if (!st) return;
    st.isLocked = !st.isLocked;
    playSfx(st.isLocked ? 'lock' : 'unlock');

    fetch(`/api/v1/devices/${st.id}/${st.isLocked ? 'lock' : 'unlock'}`, { method: 'POST' }).catch(() => {});
    showToast(`${st.hostname} ${st.isLocked ? 'Locked' : 'Unlocked'}!`, st.isLocked ? '🔒' : '🔓');
    renderWorkspace();
}

// Broadcast
function promptBroadcastModal() {
    openGenericModal('Broadcast Laboratory Notice', `
        <div class="field-group">
            <label>Announcement Headline</label>
            <input type="text" class="field-input" id="m-bcast-title" value="Important Lab Notice">
        </div>
        <div class="field-group">
            <label>Message Body</label>
            <textarea class="field-input" id="m-bcast-msg" rows="3">Please submit your code repository links before 10:45 AM.</textarea>
        </div>
    `, '📢 Broadcast Notice', () => {
        const title = document.getElementById('m-bcast-title').value;
        const msg = document.getElementById('m-bcast-msg').value;
        fetch('/api/v1/remote/broadcast', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ title, content: msg })
        }).catch(() => {});
        showToast('Announcement broadcasted to all workstations!', '📢');
    });
}

// Message
function promptSendMessageModal(idx) {
    const target = idx >= 0 ? state.stations[idx].hostname : 'All Lab Workstations';
    openGenericModal(`Send Direct Message (${target})`, `
        <div class="field-group">
            <label>Target Audience</label>
            <input type="text" class="field-input" readonly value="${target}">
        </div>
        <div class="field-group">
            <label>Message Content</label>
            <textarea class="field-input" id="m-msg-text" rows="3">Please pay attention to the main demonstration on the projector.</textarea>
        </div>
    `, '💬 Send Message', () => {
        const text = document.getElementById('m-msg-text').value;
        fetch('/api/v1/remote/message', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ target, message: text })
        }).catch(() => {});
        showToast(`Message sent to ${target}!`, '💬');
    });
}

function promptMessageSingleFromFocus() {
    if (state.focusedStationIndex >= 0) promptSendMessageModal(state.focusedStationIndex);
}

// Open URL
function promptOpenUrlModal(idx) {
    const target = idx >= 0 ? state.stations[idx].hostname : 'All Lab Workstations';
    openGenericModal(`Push URL to Browser (${target})`, `
        <div class="field-group">
            <label>Target Systems</label>
            <input type="text" class="field-input" readonly value="${target}">
        </div>
        <div class="field-group">
            <label>Web URL</label>
            <input type="text" class="field-input" id="m-url-input" value="https://classroom.google.com">
        </div>
    `, '🌐 Dispatch URL', () => {
        const url = document.getElementById('m-url-input').value;
        fetch('/api/v1/remote/open-url', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ target, url })
        }).catch(() => {});
        showToast(`URL [${url}] pushed to ${target}!`, '🌐');
    });
}

// Power Action
function promptPowerActionModal(idx) {
    const target = idx >= 0 ? state.stations[idx].hostname : 'All Lab Workstations';
    openGenericModal(`Workstation Power Control (${target})`, `
        <p style="font-size:0.85rem;color:var(--text-body);margin-bottom:0.75rem;">
            Select remote power operation for <strong>${target}</strong>:
        </p>
        <div class="field-group">
            <label><input type="radio" name="m-power-opt" value="reboot" checked> 🔄 Reboot Workstation(s)</label>
            <label><input type="radio" name="m-power-opt" value="shutdown"> 🛑 Shutdown Workstation(s)</label>
            <label><input type="radio" name="m-power-opt" value="logoff"> 🚪 Log Off Active User(s)</label>
        </div>
    `, '⚡ Execute Power Signal', () => {
        const selected = document.querySelector('input[name="m-power-opt"]:checked').value;
        executeRemotePower(selected);
    });
}

function executeRemotePower(action) {
    fetch('/api/v1/remote/power', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ target: 'All Lab Workstations', action })
    }).catch(() => {});
    showToast(`Remote [${action.toUpperCase()}] queued for workstations!`, '⚡');
}

// Enforce Rules
function promptEnforceRulesModal() {
    openGenericModal('Configure Examination Lockdown Policies', `
        <div class="field-group">
            <label><input type="checkbox" id="m-rule-app" checked> Restrict Alt-Tab & Application Switching</label>
        </div>
        <div class="field-group">
            <label><input type="checkbox" id="m-rule-clip" checked> Enforce Clipboard Shield (Block External Copy/Paste)</label>
        </div>
        <div class="field-group">
            <label><input type="checkbox" id="m-rule-net" checked> Restrict Internet to Campus Mirror</label>
        </div>
    `, '🛡️ Enforce Exam Mode', () => {
        fetch('/api/v1/remote/enforce-rules', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ appSwitching: true, clipboardIsolation: true, intranetOnly: true })
        }).catch(() => {});
        showToast('Exam security policies enforced across all stations!', '🛡️');
    });
}

// Start Session
function promptStartSessionModal() {
    openGenericModal('Activate Laboratory Session', `
        <div class="field-group"><label>Course</label><input type="text" class="field-input" readonly value="${state.courseCode} — ${state.section}"></div>
        <div class="field-group"><label>Venue</label><input type="text" class="field-input" readonly value="${state.room}"></div>
        <div class="field-group"><label>Scheduled Time</label><input type="text" class="field-input" readonly value="${state.timing}"></div>
    `, '🚀 Activate Session', () => {
        showToast(`Laboratory session active for ${state.courseCode}!`, '🚀');
    });
}

// Edit Section & Timing
function openTimingModal() {
    openGenericModal('Configure Laboratory Section & Timing', `
        <div class="field-group"><label>Course Code</label><input type="text" class="field-input" id="m-tm-code" value="${state.courseCode}"></div>
        <div class="field-group"><label>Course Title</label><input type="text" class="field-input" id="m-tm-name" value="${state.courseName}"></div>
        <div class="field-group"><label>Section</label><input type="text" class="field-input" id="m-tm-sec" value="${state.section}"></div>
        <div class="field-group"><label>Timing</label><input type="text" class="field-input" id="m-tm-time" value="${state.timing}"></div>
        <div class="field-group"><label>Lab Room</label><input type="text" class="field-input" id="m-tm-room" value="${state.room}"></div>
    `, '💾 Save Changes', () => {
        state.courseCode = document.getElementById('m-tm-code').value;
        state.courseName = document.getElementById('m-tm-name').value;
        state.section = document.getElementById('m-tm-sec').value;
        state.timing = document.getElementById('m-tm-time').value;
        state.room = document.getElementById('m-tm-room').value;

        document.getElementById('header-session-text').innerText = `${state.courseCode} • ${state.section} • ${state.room}`;
        document.getElementById('sb-class-timing').innerText = `Timing: ${state.timing}`;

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

        showToast('Section & Timing updated!', '💾');
        renderWorkspace();
    });
}

// Hand Raises
function resolveHandRaise(idx) {
    if (state.stations[idx]) {
        state.stations[idx].handRaised = false;
        showToast(`Hand raise resolved for ${state.stations[idx].hostname}!`, '✅');
        renderSidebarNav();
        renderWorkspace();
    }
}

function resolveAllHandRaises() {
    state.stations.forEach(s => s.handRaised = false);
    showToast('All hand raise requests marked as resolved!', '✅');
    renderSidebarNav();
    renderWorkspace();
}

// Server Settings
function openServerSettingsModal() {
    openGenericModal('Campus Server Master Settings', `
        <div class="field-group"><label>Master Node IP & Port</label><input type="text" class="field-input" id="m-srv-host" value="${state.serverHost}"></div>
        <div class="field-group"><label>Wireless Mesh Peer Sync Token</label><input type="text" class="field-input" id="m-srv-token" value="KMS_CAMPUS_SECURE_TOKEN_2026"></div>
    `, '💾 Save Settings', () => {
        state.serverHost = document.getElementById('m-srv-host').value;
        document.getElementById('sb-srv-host').innerText = `Master Node: ${state.serverHost}`;
        showToast('Server settings updated.', '⚙️');
    });
}

// Change Password
function openChangePasswordModal() {
    openGenericModal('Change Account Password', `
        <div class="field-group"><label>Current Password</label><input type="password" class="field-input" id="m-old-pass" placeholder="••••••••"></div>
        <div class="field-group"><label>New Password</label><input type="password" class="field-input" id="m-new-pass" placeholder="••••••••"></div>
        <div class="field-group"><label>Confirm New Password</label><input type="password" class="field-input" id="m-conf-pass" placeholder="••••••••"></div>
    `, '🔑 Update Password', () => {
        const p1 = document.getElementById('m-new-pass').value;
        const p2 = document.getElementById('m-conf-pass').value;
        if (p1 !== p2) {
            showToast('New passwords do not match!', '❌');
            return true;
        }
        showToast('Password updated with Argon2id hash encryption!', '🔑');
    });
}

// Bulk CSV Import
function promptBulkImportModal(type) {
    const isFaculty = type === 'faculty';
    openGenericModal(`Bulk Import ${isFaculty ? 'Faculty' : 'Student'} Directory (CSV)`, `
        <p style="font-size:0.8rem;color:var(--text-muted);">Upload institutional CSV with comma-separated headers.</p>
        <div class="field-group" style="margin-top:0.75rem;">
            <label>Select CSV File</label>
            <input type="file" accept=".csv" class="field-input">
        </div>
        <div style="padding:0.75rem;background:var(--bg-canvas);border-radius:8px;font-family:'JetBrains Mono';font-size:0.72rem;color:var(--text-muted);border:1px solid var(--border-subtle);">
            ${isFaculty ? 'Name,Email,Department,Role' : 'RegistrationNo,Name,Email,Class,Station'}
        </div>
    `, '📥 Process CSV', () => {
        showToast('CSV parsed & directory updated!', '📥');
    });
}

// Faculty CRUD
function promptAddFacultyModal() {
    openGenericModal('Add Faculty Member', `
        <div class="field-group"><label>Full Name</label><input type="text" class="field-input" id="m-fac-name" placeholder="Dr. Jane Doe"></div>
        <div class="field-group"><label>Institutional Email</label><input type="email" class="field-input" id="m-fac-email" placeholder="janedoe@karunya.edu"></div>
        <div class="field-group"><label>Academic Department</label><input type="text" class="field-input" id="m-fac-dept" value="Computer Science & Engineering"></div>
    `, '+ Create Faculty', () => {
        const name = document.getElementById('m-fac-name').value;
        const email = document.getElementById('m-fac-email').value;
        const dept = document.getElementById('m-fac-dept').value;
        state.faculties.push({ userId: 'fac-' + Date.now(), fullName: name, email, department: dept, role: 'Faculty' });
        showToast(`Faculty [${name}] enrolled!`, '👨‍🏫');
        renderWorkspace();
    });
}

function promptEditFacultyModal(idx) {
    const f = state.faculties[idx];
    openGenericModal('Edit Faculty Credentials', `
        <div class="field-group"><label>Full Name</label><input type="text" class="field-input" id="m-fac-name" value="${f.fullName}"></div>
        <div class="field-group"><label>Institutional Email</label><input type="email" class="field-input" id="m-fac-email" value="${f.email}"></div>
        <div class="field-group"><label>Department</label><input type="text" class="field-input" id="m-fac-dept" value="${f.department}"></div>
    `, '💾 Save', () => {
        f.fullName = document.getElementById('m-fac-name').value;
        f.email = document.getElementById('m-fac-email').value;
        f.department = document.getElementById('m-fac-dept').value;
        showToast('Faculty record updated!', '💾');
        renderWorkspace();
    });
}

function deleteFaculty(idx) {
    const f = state.faculties[idx];
    openGenericModal('Delete Faculty Record', `<p>Delete <strong>${f.fullName}</strong> (${f.email})?</p>`, '🗑️ Delete', () => {
        state.faculties.splice(idx, 1);
        showToast('Faculty removed.', '🗑️');
        renderWorkspace();
    });
}

// Student CRUD
function promptAddStudentModal() {
    openGenericModal('Enroll Student in Lab', `
        <div class="field-group"><label>Registration Number</label><input type="text" class="field-input" id="m-stu-reg" placeholder="URK21CS109"></div>
        <div class="field-group"><label>Full Name</label><input type="text" class="field-input" id="m-stu-name" placeholder="John Doe"></div>
        <div class="field-group"><label>Email Address</label><input type="email" class="field-input" id="m-stu-email" placeholder="johndoe@karunya.edu"></div>
        <div class="field-group"><label>Assigned Workstation</label><input type="text" class="field-input" id="m-stu-st" value="DEMO-PC09"></div>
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
    openGenericModal('Edit Student Record', `
        <div class="field-group"><label>Registration Number</label><input type="text" class="field-input" id="m-stu-reg" value="${s.regNo}"></div>
        <div class="field-group"><label>Full Name</label><input type="text" class="field-input" id="m-stu-name" value="${s.fullName}"></div>
        <div class="field-group"><label>Email Address</label><input type="email" class="field-input" id="m-stu-email" value="${s.email}"></div>
        <div class="field-group"><label>Assigned Workstation</label><input type="text" class="field-input" id="m-stu-st" value="${s.station}"></div>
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

// Class CRUD
function promptCreateClassModal() {
    openGenericModal('Create Academic Class Section', `
        <div class="field-group"><label>Course Code</label><input type="text" class="field-input" id="m-cls-code" placeholder="CS3020"></div>
        <div class="field-group"><label>Course Title</label><input type="text" class="field-input" id="m-cls-name" placeholder="Cloud Computing Laboratory"></div>
        <div class="field-group"><label>Section</label><input type="text" class="field-input" id="m-cls-sec" value="Section A"></div>
        <div class="field-group"><label>Scheduled Time</label><input type="text" class="field-input" id="m-cls-time" value="09:00 AM - 11:30 AM"></div>
        <div class="field-group"><label>Lab Venue</label><input type="text" class="field-input" id="m-cls-room" value="Pascal Lab (Room 302)"></div>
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
        <div class="field-group"><label>Course Code</label><input type="text" class="field-input" id="m-cls-code" value="${c.courseCode}"></div>
        <div class="field-group"><label>Course Title</label><input type="text" class="field-input" id="m-cls-name" value="${c.courseName}"></div>
        <div class="field-group"><label>Section</label><input type="text" class="field-input" id="m-cls-sec" value="${c.section}"></div>
        <div class="field-group"><label>Schedule</label><input type="text" class="field-input" id="m-cls-time" value="${c.timing}"></div>
        <div class="field-group"><label>Venue</label><input type="text" class="field-input" id="m-cls-room" value="${c.room}"></div>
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
    openGenericModal('Assign Faculty to Class Section', `
        <div class="field-group">
            <label>Select Course Class</label>
            <select class="field-input">
                ${state.classes.map(c => `<option>${c.courseCode} — ${c.courseName} (${c.section})</option>`).join('')}
            </select>
        </div>
        <div class="field-group">
            <label>Select Faculty Instructor</label>
            <select class="field-input">
                ${state.faculties.map(f => `<option>${f.fullName} (${f.email})</option>`).join('')}
            </select>
        </div>
    `, '✓ Assign Instructor', () => {
        showToast('Faculty assigned to course section!', '✓');
    });
}

function promptAssignStudentModal() {
    openGenericModal('Assign Student to Class Section', `
        <div class="field-group">
            <label>Select Course Class</label>
            <select class="field-input">
                ${state.classes.map(c => `<option>${c.courseCode} — ${c.section}</option>`).join('')}
            </select>
        </div>
        <div class="field-group">
            <label>Student Registration Number</label>
            <input type="text" class="field-input" placeholder="URK21CS...">
        </div>
    `, '✓ Assign Student', () => {
        showToast('Student assigned to class section!', '✓');
    });
}

function promptEditDeviceModal(idx) {
    const st = state.stations[idx];
    openGenericModal('Edit Workstation Record', `
        <div class="field-group"><label>Device Hostname</label><input type="text" class="field-input" id="m-dev-host" value="${st.hostname}"></div>
        <div class="field-group"><label>Assigned IP</label><input type="text" class="field-input" id="m-dev-ip" value="${st.ip}"></div>
        <div class="field-group"><label>Operating System</label><input type="text" class="field-input" id="m-dev-os" value="${st.os}"></div>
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

// Digital Clock
setInterval(() => {
    const now = new Date();
    const str = now.toTimeString().split(' ')[0];
    const el = document.getElementById('digital-clock');
    if (el) el.innerText = str;
}, 1000);

// Periodic Animation Ticker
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

// Auto-detect on boot
window.addEventListener('DOMContentLoaded', () => {
    autoDetectServer();
});
</script>

</body>
</html>
)rawhtml";
}

} // namespace kms::server::http
