#include "WebPortalController.hpp"
#include "DesktopAppHtml.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "core/common/Constants.hpp"
#include <sstream>

namespace kms::server::http {

void WebPortalController::registerRoutes(HttpRouter& router) {
    // 0. Desktop Management Console (Matching Windows Native Desktop App)
    auto desktopHandler = [](const HttpRequest&) {
        return HttpResponse::raw(200, "text/html; charset=utf-8", getDesktopAppHtml());
    };
    router.get("/desktop", desktopHandler);
    router.get("/desktop/", desktopHandler);
    router.get("/app", desktopHandler);
    router.get("/console", desktopHandler);

    // 1. Root Portal Hub
    auto hubHandler = [](const HttpRequest&) {
        return HttpResponse::raw(200, "text/html; charset=utf-8", getPortalHubHtml());
    };
    router.get("/", hubHandler);
    router.get("/portal", hubHandler);
    router.get("/portals", hubHandler);
    router.get("/hub", hubHandler);

    // 2. Student Portal
    auto studentHandler = [](const HttpRequest&) {
        return HttpResponse::raw(200, "text/html; charset=utf-8", getStudentPortalHtml());
    };
    router.get("/student", studentHandler);
    router.get("/student/", studentHandler);
    router.get("/student/dashboard", studentHandler);

    // 3. Faculty Portal
    auto facultyHandler = [](const HttpRequest&) {
        return HttpResponse::raw(200, "text/html; charset=utf-8", getFacultyPortalHtml());
    };
    router.get("/faculty", facultyHandler);
    router.get("/faculty/", facultyHandler);
    router.get("/faculty/dashboard", facultyHandler);
    router.get("/faculty/monitoring", facultyHandler);

    // 4. Admin Portal
    auto adminHandler = [](const HttpRequest&) {
        return HttpResponse::raw(200, "text/html; charset=utf-8", getAdminPortalHtml());
    };
    router.get("/admin", adminHandler);
    router.get("/admin/", adminHandler);
    router.get("/admin/dashboard", adminHandler);

    // 5. Login Portal
    auto loginHandler = [](const HttpRequest&) {
        return HttpResponse::raw(200, "text/html; charset=utf-8", getLoginPortalHtml());
    };
    router.get("/login", loginHandler);
    router.get("/login/", loginHandler);
    router.get("/auth", loginHandler);
}

// -------------------------------------------------------------------------------------------------
// 0. DESKTOP MANAGEMENT CONSOLE HTML (PORTED FROM WINDOWS NATIVE DESKTOP APP)
// -------------------------------------------------------------------------------------------------
std::string WebPortalController::getDesktopAppHtml() {
    return getDesktopAppHtmlContent();
}

// -------------------------------------------------------------------------------------------------
// 1. PORTAL HUB HTML (WHITE THEME)
// -------------------------------------------------------------------------------------------------
std::string WebPortalController::getPortalHubHtml() {
    return R"rawhtml(<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Karunya Monitoring System (KMS) - Campus Portal</title>
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link href="https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700;800&family=Outfit:wght@400;600;700;800&family=JetBrains+Mono:wght@400;500&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-base: #f8fafc;
            --bg-surface: #ffffff;
            --bg-card: rgba(255, 255, 255, 0.9);
            --border: #e2e8f0;
            --border-hover: #cbd5e1;
            --accent-blue: #0d529c;
            --accent-blue-light: #2563eb;
            --accent-cyan: #0284c7;
            --accent-green: #059669;
            --accent-purple: #7c3aed;
            --accent-amber: #d97706;
            --text-main: #0f172a;
            --text-muted: #64748b;
            --shadow-sm: 0 2px 8px rgba(0, 0, 0, 0.04);
            --shadow-md: 0 12px 28px rgba(0, 0, 0, 0.06);
            --shadow-lg: 0 20px 40px rgba(0, 0, 0, 0.08);
        }
        * { box-sizing: border-box; margin: 0; padding: 0; }
        body {
            font-family: 'Inter', sans-serif;
            background: linear-gradient(135deg, #f8fafc 0%, #eff6ff 40%, #f0fdf4 100%);
            color: var(--text-main);
            min-height: 100vh;
            display: flex;
            flex-direction: column;
            overflow-x: hidden;
        }
        header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            padding: 1.2rem 3rem;
            border-bottom: 1px solid var(--border);
            backdrop-filter: blur(16px);
            background: rgba(255, 255, 255, 0.88);
            position: sticky;
            top: 0;
            z-index: 50;
            box-shadow: var(--shadow-sm);
        }
        .brand {
            display: flex;
            align-items: center;
            gap: 1rem;
        }
        .brand-logo {
            width: 44px;
            height: 44px;
            background: linear-gradient(135deg, var(--accent-blue), var(--accent-blue-light));
            border-radius: 12px;
            display: flex;
            align-items: center;
            justify-content: center;
            font-family: 'Outfit', sans-serif;
            font-weight: 800;
            font-size: 1.4rem;
            color: #fff;
            box-shadow: 0 4px 12px rgba(13, 82, 156, 0.25);
        }
        .brand-text h1 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.25rem;
            font-weight: 700;
            color: var(--text-main);
            letter-spacing: -0.02em;
        }
        .brand-text p {
            font-size: 0.75rem;
            color: var(--text-muted);
            letter-spacing: 0.05em;
            text-transform: uppercase;
        }
        .nav-links {
            display: flex;
            align-items: center;
            gap: 1.5rem;
        }
        .nav-link {
            color: var(--text-muted);
            text-decoration: none;
            font-weight: 600;
            font-size: 0.9rem;
            transition: color 0.2s;
        }
        .nav-link:hover { color: var(--accent-blue); }
        .btn-auth {
            background: linear-gradient(135deg, var(--accent-blue), var(--accent-blue-light));
            color: #fff;
            padding: 0.6rem 1.4rem;
            border-radius: 8px;
            text-decoration: none;
            font-weight: 600;
            font-size: 0.9rem;
            box-shadow: 0 4px 12px rgba(13, 82, 156, 0.2);
            transition: all 0.2s;
        }
        .btn-auth:hover { transform: translateY(-2px); box-shadow: 0 6px 16px rgba(13, 82, 156, 0.35); }
        .hero {
            max-width: 1200px;
            margin: 3.5rem auto 2rem;
            padding: 0 2rem;
            text-align: center;
        }
        .badge-live {
            display: inline-flex;
            align-items: center;
            gap: 0.5rem;
            background: #ecfdf5;
            border: 1px solid #a7f3d0;
            color: var(--accent-green);
            padding: 0.35rem 0.9rem;
            border-radius: 50px;
            font-size: 0.8rem;
            font-weight: 600;
            margin-bottom: 1.5rem;
            box-shadow: var(--shadow-sm);
        }
        .pulse-dot {
            width: 8px;
            height: 8px;
            background: var(--accent-green);
            border-radius: 50%;
            box-shadow: 0 0 10px var(--accent-green);
            animation: pulse 2s infinite;
        }
        @keyframes pulse { 0%, 100% { opacity: 1; transform: scale(1); } 50% { opacity: 0.4; transform: scale(1.3); } }
        .hero h2 {
            font-family: 'Outfit', sans-serif;
            font-size: 3rem;
            font-weight: 800;
            line-height: 1.15;
            margin-bottom: 1rem;
            color: var(--text-main);
        }
        .hero p {
            font-size: 1.1rem;
            color: var(--text-muted);
            max-width: 700px;
            margin: 0 auto 3rem;
            line-height: 1.6;
        }
        .portals-grid {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(320px, 1fr));
            gap: 2rem;
            max-width: 1200px;
            margin: 0 auto 4rem;
            padding: 0 2rem;
            width: 100%;
        }
        .portal-card {
            background: var(--bg-card);
            border: 1px solid var(--border);
            border-radius: 20px;
            padding: 2.2rem;
            backdrop-filter: blur(12px);
            transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);
            position: relative;
            overflow: hidden;
            display: flex;
            flex-direction: column;
            justify-content: space-between;
            box-shadow: var(--shadow-sm);
        }
        .portal-card::before {
            content: '';
            position: absolute;
            top: 0; left: 0; right: 0; height: 4px;
            background: linear-gradient(90deg, transparent, var(--card-accent), transparent);
            opacity: 0;
            transition: opacity 0.3s;
        }
        .portal-card:hover {
            transform: translateY(-6px);
            border-color: var(--card-accent);
            box-shadow: var(--shadow-lg);
        }
        .portal-card:hover::before { opacity: 1; }
        .card-icon {
            width: 54px;
            height: 54px;
            border-radius: 14px;
            display: flex;
            align-items: center;
            justify-content: center;
            font-size: 1.8rem;
            margin-bottom: 1.5rem;
            background: #f1f5f9;
            border: 1px solid var(--border);
        }
        .portal-card h3 {
            font-family: 'Outfit', sans-serif;
            font-size: 1.5rem;
            font-weight: 700;
            color: var(--text-main);
            margin-bottom: 0.8rem;
        }
        .portal-card p {
            color: var(--text-muted);
            font-size: 0.95rem;
            line-height: 1.6;
            margin-bottom: 2rem;
        }
        .portal-link {
            display: inline-flex;
            align-items: center;
            justify-content: center;
            gap: 0.5rem;
            width: 100%;
            padding: 0.85rem 1.2rem;
            border-radius: 10px;
            text-decoration: none;
            font-weight: 600;
            font-size: 0.95rem;
            background: #f8fafc;
            color: var(--text-main);
            border: 1px solid var(--border);
            transition: all 0.2s;
        }
        .portal-link:hover {
            background: var(--card-accent);
            color: #fff;
            border-color: var(--card-accent);
            box-shadow: 0 4px 16px rgba(0, 0, 0, 0.12);
        }
        .telemetry-strip {
            background: #ffffff;
            border-top: 1px solid var(--border);
            border-bottom: 1px solid var(--border);
            padding: 1.5rem 2rem;
            margin-top: auto;
            box-shadow: var(--shadow-sm);
        }
        .telemetry-content {
            max-width: 1200px;
            margin: 0 auto;
            display: flex;
            justify-content: space-around;
            flex-wrap: wrap;
            gap: 2rem;
        }
        .stat-item { text-align: center; }
        .stat-val {
            font-family: 'Outfit', sans-serif;
            font-size: 1.8rem;
            font-weight: 700;
            color: var(--accent-blue);
        }
        .stat-label {
            font-size: 0.8rem;
            color: var(--text-muted);
            text-transform: uppercase;
            letter-spacing: 0.05em;
            margin-top: 0.2rem;
        }
        footer {
            padding: 2rem;
            text-align: center;
            color: var(--text-muted);
            font-size: 0.85rem;
            background: #f8fafc;
        }
    </style>
</head>
<body>
    <header>
        <div class="brand">
            <div class="brand-logo">K</div>
            <div class="brand-text">
                <h1>Karunya Monitoring System</h1>
                <p>Enterprise Lab Security & Management</p>
            </div>
        </div>
        <div class="nav-links">
            <a href="/desktop" class="nav-link" style="color:var(--accent-blue);font-weight:700;">🖥️ Desktop Console</a>
            <a href="/student" class="nav-link">Student</a>
            <a href="/faculty" class="nav-link">Faculty</a>
            <a href="/admin" class="nav-link">Admin</a>
            <a href="/login" class="btn-auth">Sign In</a>
        </div>
    </header>

    <main class="hero">
        <div class="badge-live">
            <div class="pulse-dot"></div>
            <span>KMS Master Server v1.0.0 Online</span>
        </div>
        <h2>Enterprise University Laboratory Portal</h2>
        <p>KMS Phase 0 monitoring console with development/demo telemetry, policy status, and planned remote workstation management.</p>
        <div style="margin-top:1.5rem;">
            <a href="/desktop" class="btn-auth" style="display:inline-flex;align-items:center;gap:0.5rem;padding:0.85rem 2rem;font-size:1.05rem;border-radius:10px;">
                🖥️ Launch KMS Desktop Management Console &rarr;
            </a>
        </div>
    </main>

    <section class="portals-grid">
        <!-- Desktop Management Console Card -->
        <div class="portal-card" style="--card-accent: var(--accent-blue);border-color:#bfdbfe;background:#eff6ff;">
            <div>
                <div class="card-icon" style="background:#dbeafe;color:var(--accent-blue);">🖥️</div>
                <h3>Desktop Management Console</h3>
                <p>The complete native-style desktop management console featuring real-time workstation grid, live canvas preview, interactive remote control, session scheduling, and admin governance.</p>
            </div>
            <a href="/desktop" id="btn-portal-desktop" class="portal-link" style="background:var(--accent-blue);color:#fff;">Launch Desktop Console &rarr;</a>
        </div>

        <!-- Student Portal Card -->
        <div class="portal-card" style="--card-accent: var(--accent-cyan);">
            <div>
                <div class="card-icon">🎓</div>
                <h3>Student Portal</h3>
                <p>Access your scheduled laboratory sessions, review configured exam policies, verify attendance information, and review available faculty assistance.</p>
            </div>
            <a href="/student" id="btn-portal-student" class="portal-link">Launch Student Portal &rarr;</a>
        </div>

        <!-- Faculty Portal Card -->
        <div class="portal-card" style="--card-accent: var(--accent-blue);">
            <div>
                <div class="card-icon">👨‍🏫</div>
                <h3>Faculty Instructor Portal</h3>
                <p>Faculty monitoring console with Phase 0 demo workstation data. Live screen streaming, remote control, and workstation assistance are planned for later phases.</p>
            </div>
            <a href="/faculty" id="btn-portal-faculty" class="portal-link">Launch Faculty Console &rarr;</a>
        </div>

        <!-- Admin Portal Card -->
        <div class="portal-card" style="--card-accent: var(--accent-purple);">
            <div>
                <div class="card-icon">🛡️</div>
                <h3>Admin Control Center</h3>
                <p>Manage university faculty & student rosters, schedule lab classes, approve network devices, and inspect live security audit trails.</p>
            </div>
            <a href="/admin" id="btn-portal-admin" class="portal-link">Launch Admin Portal &rarr;</a>
        </div>
    </section>

    <div class="telemetry-strip">
        <div class="telemetry-content">
            <div class="stat-item">
                <div class="stat-val" id="stat-devices">Online</div>
                <div class="stat-label">Lab Network Status</div>
            </div>
            <div class="stat-item">
                <div class="stat-val" id="stat-latency">&lt; 1 ms</div>
                <div class="stat-label">Engine Latency</div>
            </div>
            <div class="stat-item">
                <div class="stat-val">30 / 60 FPS</div>
                <div class="stat-label">Target Streaming Rate</div>
            </div>
            <div class="stat-item">
                <div class="stat-val">Configured</div>
                <div class="stat-label">Security Sandbox</div>
            </div>
        </div>
    </div>

    <footer>
        &copy; 2026 Karunya Institute of Technology and Sciences. All rights reserved. KMS Multi-Platform University Suite.
    </footer>

    <script>
        fetch('/api/v1/health')
            .then(r => r.json())
            .then(data => {
                if (data.onlineDevices !== undefined) {
                    document.getElementById('stat-devices').innerText = data.onlineDevices + ' Workstations';
                }
            })
            .catch(() => {});
    </script>
</body>
</html>)rawhtml";
}

// -------------------------------------------------------------------------------------------------
// 2. STUDENT PORTAL HTML (WHITE THEME)
// -------------------------------------------------------------------------------------------------
std::string WebPortalController::getStudentPortalHtml() {
    return R"rawhtml(<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>KMS Student Portal - Laboratory Dashboard</title>
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link href="https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700;800&family=Outfit:wght@400;600;700;800&family=JetBrains+Mono:wght@400;500&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-base: #f8fafc;
            --bg-surface: #ffffff;
            --bg-card: #ffffff;
            --border: #e2e8f0;
            --accent-blue: #0d529c;
            --accent-cyan: #0284c7;
            --accent-green: #059669;
            --accent-amber: #d97706;
            --accent-red: #dc2626;
            --text-main: #0f172a;
            --text-muted: #64748b;
            --shadow-sm: 0 2px 8px rgba(0, 0, 0, 0.04);
            --shadow-md: 0 10px 25px rgba(0, 0, 0, 0.06);
        }
        * { box-sizing: border-box; margin: 0; padding: 0; }
        body {
            font-family: 'Inter', sans-serif;
            background: linear-gradient(135deg, #f8fafc 0%, #f0f9ff 100%);
            color: var(--text-main);
            min-height: 100vh;
            display: flex;
            flex-direction: column;
        }
        header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            padding: 1.2rem 2.5rem;
            border-bottom: 1px solid var(--border);
            backdrop-filter: blur(16px);
            background: rgba(255, 255, 255, 0.9);
            box-shadow: var(--shadow-sm);
        }
        .brand { display: flex; align-items: center; gap: 0.8rem; }
        .brand-badge {
            background: #e0f2fe;
            color: var(--accent-cyan);
            font-weight: 800;
            font-size: 0.75rem;
            padding: 0.2rem 0.6rem;
            border-radius: 6px;
            text-transform: uppercase;
        }
        .brand h1 { font-family: 'Outfit', sans-serif; font-size: 1.2rem; font-weight: 700; color: var(--text-main); }
        .user-pill {
            display: flex;
            align-items: center;
            gap: 0.8rem;
            background: #f1f5f9;
            padding: 0.4rem 1rem;
            border-radius: 50px;
            border: 1px solid var(--border);
            font-size: 0.85rem;
            color: var(--text-main);
        }
        .user-dot { width: 8px; height: 8px; border-radius: 50%; background: var(--accent-green); }
        .container {
            max-width: 1100px;
            margin: 2.5rem auto;
            padding: 0 1.5rem;
            width: 100%;
            display: grid;
            grid-template-columns: 1fr 340px;
            gap: 2rem;
        }
        .card {
            background: var(--bg-card);
            border: 1px solid var(--border);
            border-radius: 18px;
            padding: 2rem;
            box-shadow: var(--shadow-sm);
        }
        .card-header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 1.5rem;
            padding-bottom: 1rem;
            border-bottom: 1px solid var(--border);
        }
        .card-header h2 { font-family: 'Outfit', sans-serif; font-size: 1.3rem; color: var(--text-main); }
        .session-info-grid {
            display: grid;
            grid-template-columns: repeat(2, 1fr);
            gap: 1.2rem;
            margin-bottom: 2rem;
        }
        .info-box {
            background: #f8fafc;
            border: 1px solid var(--border);
            border-radius: 12px;
            padding: 1rem 1.2rem;
        }
        .info-box span { font-size: 0.75rem; color: var(--text-muted); text-transform: uppercase; letter-spacing: 0.05em; display: block; margin-bottom: 0.3rem; }
        .info-box strong { font-size: 1.05rem; font-weight: 600; color: var(--text-main); }
        .rules-list { display: flex; flex-direction: column; gap: 1rem; }
        .rule-item {
            display: flex;
            align-items: flex-start;
            gap: 1rem;
            background: #f8fafc;
            border: 1px solid var(--border);
            border-radius: 12px;
            padding: 1rem;
        }
        .rule-icon {
            font-size: 1.3rem;
            background: #ffffff;
            width: 38px;
            height: 38px;
            border-radius: 10px;
            display: flex;
            align-items: center;
            justify-content: center;
            flex-shrink: 0;
            border: 1px solid var(--border);
        }
        .rule-text h4 { font-size: 0.95rem; font-weight: 600; margin-bottom: 0.2rem; color: var(--text-main); }
        .rule-text p { font-size: 0.8rem; color: var(--text-muted); }
        .hand-raise-card {
            display: flex;
            flex-direction: column;
            align-items: center;
            text-align: center;
            justify-content: center;
            gap: 1.5rem;
        }
        .btn-hand {
            width: 140px;
            height: 140px;
            border-radius: 50%;
            border: none;
            background: radial-gradient(circle, #fbbf24 0%, var(--accent-amber) 100%);
            color: #fff;
            font-size: 3.5rem;
            cursor: pointer;
            box-shadow: 0 10px 25px rgba(217, 119, 6, 0.3);
            transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);
            display: flex;
            align-items: center;
            justify-content: center;
        }
        .btn-hand:hover { transform: scale(1.08); box-shadow: 0 15px 35px rgba(217, 119, 6, 0.45); }
        .btn-hand.raised {
            background: radial-gradient(circle, #34d399 0%, var(--accent-green) 100%);
            box-shadow: 0 10px 30px rgba(5, 150, 105, 0.4);
        }
        .status-badge {
            background: #ecfdf5;
            color: var(--accent-green);
            border: 1px solid #a7f3d0;
            padding: 0.4rem 1rem;
            border-radius: 50px;
            font-size: 0.85rem;
            font-weight: 600;
        }
        @media (max-width: 860px) {
            .container { grid-template-columns: 1fr; }
        }
    </style>
</head>
<body>
    <header>
        <div class="brand">
            <h1>KMS Student Console</h1>
            <span class="brand-badge">Student Mode</span>
        </div>
        <div class="user-pill">
            <div class="user-dot"></div>
            <span id="user-display">Loading Student Session...</span>
            <a href="/" style="color: var(--accent-blue); text-decoration: none; font-weight: 600; margin-left: 0.5rem;">&larr; Hub</a>
        </div>
    </header>

    <main class="container">
        <!-- Main Session Details -->
        <div class="card">
            <div class="card-header">
                <h2>Active Laboratory Session</h2>
                <span class="status-badge" id="session-status">● Querying Session...</span>
            </div>

            <div class="session-info-grid">
                <div class="info-box">
                    <span>Course & Section</span>
                    <strong id="student-course">Checking Session...</strong>
                </div>
                <div class="info-box">
                    <span>Laboratory Name</span>
                    <strong id="student-labname">Operating Systems & Networking Lab</strong>
                </div>
                <div class="info-box">
                    <span>Lab Room</span>
                    <strong id="student-room">Checking Session...</strong>
                </div>
                <div class="info-box">
                    <span>Faculty Instructor</span>
                    <strong id="student-faculty">Checking Session...</strong>
                </div>
            </div>

            <div class="card-header" style="margin-top: 2rem;">
                <h2>Exam Policy Status / Planned Enforcement</h2>
            </div>
            <div class="rules-list">
                <div class="rule-item">
                    <div class="rule-icon">🔒</div>
                    <div class="rule-text">
                        <h4>Application Switching Lockdown (Rule 1)</h4>
                        <p>Policy configured — agent-side focus lockdown and Alt+Tab monitoring planned for future phase.</p>
                    </div>
                </div>
                <div class="rule-item">
                    <div class="rule-icon">📋</div>
                    <div class="rule-text">
                        <h4>Clipboard Restriction (Rule 2)</h4>
                        <p>Policy configured — agent-side clipboard restriction planned for future phase.</p>
                    </div>
                </div>
                <div class="rule-item">
                    <div class="rule-icon">📺</div>
                    <div class="rule-text">
                        <h4>Screen Telemetry Status (Rule 3)</h4>
                        <p>Screen streaming planned — not currently available. WebRTC screen streaming is planned for a future implementation phase.</p>
                    </div>
                </div>
            </div>
        </div>

        <!-- Hand Raise & Assistance Sidebar -->
        <div class="card hand-raise-card">
            <h2 style="font-family: 'Outfit', sans-serif; font-size: 1.25rem;">Need Faculty Assistance?</h2>
            <p style="font-size: 0.85rem; color: var(--text-muted);">Click the button below to notify your instructor. Your question will be queued on the instructor console.</p>
            
            <button id="btn-hand-raise" class="btn-hand" onclick="toggleHandRaise()">✋</button>
            <div id="hand-status-text" style="font-size: 0.9rem; font-weight: 600; color: var(--text-muted);">Hand is Lowered</div>
        </div>
    </main>

    <script>
        let handRaised = false;
        function toggleHandRaise() {
            handRaised = !handRaised;
            const btn = document.getElementById('btn-hand-raise');
            const txt = document.getElementById('hand-status-text');
            if (handRaised) {
                btn.classList.add('raised');
                txt.innerText = '✋ Hand Raised! Instructor Notified';
                txt.style.color = 'var(--accent-green)';
            } else {
                btn.classList.remove('raised');
                txt.innerText = 'Hand is Lowered';
                txt.style.color = 'var(--text-muted)';
            }
            fetch('/api/v1/student/hand-raise', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ raised: handRaised })
            }).catch(() => {});
        }

        document.addEventListener('DOMContentLoaded', () => {
            const token = localStorage.getItem('kms_token');
            if (!token) {
                document.getElementById('user-display').innerText = 'Not Authenticated (Guest)';
            } else {
                fetch('/api/v1/auth/me', { headers: { 'Authorization': 'Bearer ' + token } })
                    .then(r => r.json())
                    .then(user => {
                        if (user.fullName || user.username) {
                            document.getElementById('user-display').innerText = (user.fullName || user.username) + ' (' + user.role + ')';
                        }
                    })
                    .catch(() => {});
            }

            fetch('/api/v1/student/active-session', { headers: token ? { 'Authorization': 'Bearer ' + token } : {} })
                .then(r => r.json())
                .then(data => {
                    const statusElem = document.getElementById('session-status');
                    if (data.active) {
                        statusElem.innerText = '● Session Active';
                        statusElem.style.background = '#ecfdf5';
                        statusElem.style.color = 'var(--accent-green)';
                        document.getElementById('student-course').innerText = (data.courseCode || '') + ' — ' + (data.title || 'Active Session');
                        document.getElementById('student-room').innerText = data.labRoom || 'Assigned Lab Room';
                        document.getElementById('student-faculty').innerText = data.facultyName || data.facultyId || 'Assigned Faculty';
                    } else {
                        statusElem.innerText = '● No Active Session';
                        statusElem.style.background = '#fef2f2';
                        statusElem.style.color = '#dc2626';
                        document.getElementById('student-course').innerText = 'No active laboratory session';
                        document.getElementById('student-room').innerText = 'N/A';
                        document.getElementById('student-faculty').innerText = 'N/A';
                    }
                })
                .catch(() => {
                    document.getElementById('session-status').innerText = '● Offline';
                    document.getElementById('student-course').innerText = 'No active laboratory session';
                    document.getElementById('student-room').innerText = 'N/A';
                    document.getElementById('student-faculty').innerText = 'N/A';
                });
        });
    </script>
</body>
</html>)rawhtml";
}

// -------------------------------------------------------------------------------------------------
// 3. FACULTY PORTAL HTML (WHITE THEME)
// -------------------------------------------------------------------------------------------------
std::string WebPortalController::getFacultyPortalHtml() {
    return R"rawhtml(<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>KMS Faculty Portal - Phase 0 Demo Monitoring</title>
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link href="https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700;800&family=Outfit:wght@400;600;700;800&family=JetBrains+Mono:wght@400;500&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-base: #f8fafc;
            --bg-surface: #ffffff;
            --bg-card: #ffffff;
            --border: #e2e8f0;
            --accent-blue: #0d529c;
            --accent-blue-light: #2563eb;
            --accent-cyan: #0284c7;
            --accent-green: #059669;
            --accent-purple: #7c3aed;
            --accent-amber: #d97706;
            --accent-red: #dc2626;
            --text-main: #0f172a;
            --text-muted: #64748b;
            --shadow-sm: 0 2px 6px rgba(0, 0, 0, 0.04);
            --shadow-md: 0 10px 25px rgba(0, 0, 0, 0.08);
        }
        * { box-sizing: border-box; margin: 0; padding: 0; }
        body {
            font-family: 'Inter', sans-serif;
            background: #f8fafc;
            color: var(--text-main);
            min-height: 100vh;
            display: flex;
            flex-direction: column;
        }
        header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            padding: 1rem 2rem;
            border-bottom: 1px solid var(--border);
            backdrop-filter: blur(16px);
            background: rgba(255, 255, 255, 0.95);
            position: sticky; top: 0; z-index: 40;
            box-shadow: var(--shadow-sm);
        }
        .brand { display: flex; align-items: center; gap: 0.8rem; }
        .brand h1 { font-family: 'Outfit', sans-serif; font-size: 1.25rem; font-weight: 700; color: var(--text-main); }
        .brand-badge {
            background: #dbeafe;
            color: var(--accent-blue);
            font-weight: 700;
            font-size: 0.75rem;
            padding: 0.2rem 0.6rem;
            border-radius: 6px;
        }
        .toolbar {
            display: flex;
            gap: 0.6rem;
            padding: 0.8rem 2rem;
            background: #ffffff;
            border-bottom: 1px solid var(--border);
            flex-wrap: wrap;
            box-shadow: var(--shadow-sm);
        }
        .btn-tool {
            display: inline-flex;
            align-items: center;
            gap: 0.4rem;
            padding: 0.5rem 0.9rem;
            border-radius: 8px;
            font-size: 0.85rem;
            font-weight: 600;
            border: 1px solid var(--border);
            background: #f8fafc;
            color: var(--text-main);
            cursor: pointer;
            transition: all 0.2s;
        }
        .btn-tool:hover { transform: translateY(-1px); box-shadow: var(--shadow-sm); }
        .btn-red { background: #fee2e2; color: #dc2626; border-color: #fca5a5; }
        .btn-red:hover { background: #dc2626; color: #fff; }
        .btn-green { background: #dcfce7; color: #16a34a; border-color: #86efac; }
        .btn-green:hover { background: #16a34a; color: #fff; }
        .btn-blue { background: #e0f2fe; color: #0284c7; border-color: #7dd3fc; }
        .btn-blue:hover { background: #0284c7; color: #fff; }
        .btn-purple { background: #f3e8ff; color: #7c3aed; border-color: #d8b4fe; }
        .btn-purple:hover { background: #7c3aed; color: #fff; }
        .btn-teal { background: #ccfbf1; color: #0d9488; border-color: #5eead4; }
        .btn-teal:hover { background: #0d9488; color: #fff; }
        .btn-amber { background: #fef3c7; color: #d97706; border-color: #fcd34d; }
        .btn-amber:hover { background: #d97706; color: #fff; }
        .grid-container {
            padding: 1.5rem 2rem;
            display: grid;
            grid-template-columns: repeat(auto-fill, minmax(240px, 1fr));
            gap: 1.2rem;
            flex-grow: 1;
        }
        .station-tile {
            background: var(--bg-card);
            border: 1px solid var(--border);
            border-radius: 14px;
            padding: 0.8rem;
            cursor: pointer;
            transition: all 0.2s;
            position: relative;
            box-shadow: var(--shadow-sm);
        }
        .station-tile:hover {
            transform: translateY(-3px);
            border-color: var(--accent-blue-light);
            box-shadow: var(--shadow-md);
        }
        .station-screen {
            width: 100%;
            height: 125px;
            background: #f1f5f9;
            border-radius: 8px;
            overflow: hidden;
            display: flex;
            align-items: center;
            justify-content: center;
            border: 1px solid var(--border);
            position: relative;
        }
        .lock-overlay {
            position: absolute;
            inset: 0;
            background: rgba(220, 38, 38, 0.9);
            display: flex;
            flex-direction: column;
            align-items: center;
            justify-content: center;
            gap: 0.3rem;
            color: #fff;
            font-weight: 700;
            font-size: 0.85rem;
        }
        .station-meta {
            margin-top: 0.6rem;
            display: flex;
            justify-content: space-between;
            align-items: center;
        }
        .station-title { font-size: 0.85rem; font-weight: 700; color: var(--text-main); }
        .station-sub { font-size: 0.75rem; color: var(--text-muted); }
        .status-dot { width: 8px; height: 8px; border-radius: 50%; background: var(--accent-green); }
        
        /* Modal */
        .modal-bg {
            display: none;
            position: fixed; inset: 0;
            background: rgba(15, 23, 42, 0.6);
            backdrop-filter: blur(6px);
            z-index: 100;
            align-items: center;
            justify-content: center;
        }
        .modal-box {
            background: #ffffff;
            border: 1px solid var(--border);
            border-radius: 20px;
            width: 90%;
            max-width: 950px;
            padding: 1.5rem 2rem;
            box-shadow: var(--shadow-md);
        }
        .modal-hdr {
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 1rem;
        }
        .modal-close {
            background: none; border: none; color: var(--text-muted); font-size: 1.5rem; cursor: pointer;
        }
        .modal-close:hover { color: var(--text-main); }
        .modal-view {
            width: 100%;
            height: 480px;
            background: #f8fafc;
            border: 1px solid var(--border);
            border-radius: 12px;
            overflow: hidden;
            display: flex;
            align-items: center;
            justify-content: center;
            margin-bottom: 1.2rem;
        }
        .modal-btns {
            display: flex;
            gap: 0.8rem;
            flex-wrap: wrap;
        }
    </style>
</head>
<body>
    <header>
        <div class="brand">
            <h1>KMS Faculty Console</h1>
            <span class="brand-badge">Faculty Monitoring Console — Phase 0 Demo</span>
        </div>
        <div style="display: flex; align-items: center; gap: 1rem;">
            <span style="font-size: 0.85rem; color: var(--text-muted);" id="faculty-user-display">Faculty: <strong id="faculty-name">Loading...</strong></span>
            <a href="/" style="color: var(--accent-blue); text-decoration: none; font-size: 0.85rem; font-weight: 600;">&larr; Hub</a>
        </div>
    </header>

    <div id="demo-banner" style="background: #eff6ff; color: #1e40af; border-bottom: 1px solid #bfdbfe; padding: 0.5rem 2rem; font-size: 0.8rem; font-weight: 600; text-align: center;">
        DEVELOPMENT DEMO DATA — No Connected Agents (Agent↔Server transport is a Phase-1 target)
    </div>

    <div class="toolbar">
        <button class="btn-tool btn-red" onclick="executeVeyon('LOCK_ALL')">🔒 Lock All Screens (Sim)</button>
        <button class="btn-tool btn-green" onclick="executeVeyon('UNLOCK_ALL')">🔓 Unlock All (Sim)</button>
        <button class="btn-tool btn-blue" onclick="executeVeyon('BROADCAST')">📢 Broadcast Screen</button>
        <button class="btn-tool btn-purple" onclick="executeVeyon('ENFORCE_RULES')">⚡ Enforce Lab Rules (Sim)</button>
        <button class="btn-tool btn-teal" onclick="promptAnnouncement()">💬 Announcement</button>
        <button class="btn-tool btn-amber" onclick="promptRemoteUrl()">🌐 Remote URL</button>
        <button class="btn-tool" style="background: #e2e8f0;" onclick="executeVeyon('REBOOT_LAB')">⚡ Reboot Lab (Sim)</button>
    </div>

    <main class="grid-container" id="stations-grid">
        <!-- Rendered dynamically -->
    </main>

    <!-- Inspection Modal -->
    <div id="focus-modal" class="modal-bg">
        <div class="modal-box">
            <div class="modal-hdr">
                <h3 id="modal-title" style="font-family: 'Outfit', sans-serif;">Student Screen Preview — Workstation</h3>
                <button class="modal-close" onclick="closeModal()">✕</button>
            </div>
            <div class="modal-view">
                <canvas id="stream-canvas" width="1920" height="1080" style="width: 100%; height: 100%; object-fit: contain;"></canvas>
            </div>
            <div class="modal-btns">
                <button class="btn-tool btn-red" id="btn-modal-lock" onclick="toggleModalLock()">🔒 Lock Workstation (Sim)</button>
                <button class="btn-tool btn-purple" onclick="alert('Remote Control Unavailable — Interactive mouse & keyboard takeover is planned for Phase 1/5.')">🎮 Takeover Control</button>
                <button class="btn-tool btn-teal" onclick="promptAnnouncement()">💬 Send Message</button>
                <button class="btn-tool btn-amber" onclick="promptRemoteUrl()">🌐 Launch URL</button>
                <button class="btn-tool" style="background: #e2e8f0;" onclick="alert('Reboot Request Recorded (Simulation) — Remote agent transport is unattached.')">⚡ Reboot Station</button>
            </div>
        </div>
    </div>

    <script>
        let stations = [];
        let activeIdx = -1;

        function loadDevices() {
            const token = localStorage.getItem('kms_token');

            if (token) {
                fetch('/api/v1/auth/me', { headers: { 'Authorization': 'Bearer ' + token } })
                    .then(r => r.json())
                    .then(u => {
                        if (u.fullName || u.username) {
                            document.getElementById('faculty-name').innerText = u.fullName || u.username;
                        }
                    })
                    .catch(() => {});

                fetch('/api/v1/classes', { headers: { 'Authorization': 'Bearer ' + token } })
                    .then(r => r.json())
                    .then(cData => {
                        if (!cData.classes || cData.classes.length === 0) {
                            const banner = document.getElementById('demo-banner');
                            if (banner) {
                                banner.innerText = 'No classes assigned to authenticated faculty account';
                                banner.style.background = '#fef3c7';
                                banner.style.color = '#92400e';
                            }
                        }
                    })
                    .catch(() => {});
            }

            fetch('/api/v1/devices', token ? { headers: { 'Authorization': 'Bearer ' + token } } : {})
                .then(r => r.json())
                .then(data => {
                    const demoBanner = document.getElementById('demo-banner');
                    if (data.devices && data.devices.length > 0) {
                        stations = data.devices;
                        if (demoBanner) demoBanner.style.display = 'none';
                    } else {
                        if (demoBanner && !demoBanner.innerText.includes('No classes assigned')) {
                            demoBanner.style.display = 'block';
                            demoBanner.innerText = 'No connected student workstations found in the registry.';
                        }
                        stations = [];
                    }
                    renderGrid();
                })
                .catch(() => { renderGrid(); });
        }

        function renderGrid() {
            const grid = document.getElementById('stations-grid');
            grid.innerHTML = '';
            stations.forEach((st, idx) => {
                const tile = document.createElement('div');
                tile.className = 'station-tile';
                tile.onclick = () => openModal(idx);
                tile.innerHTML = `
                    <div class="station-screen">
                        <div style="font-family: 'JetBrains Mono', monospace; font-size: 0.75rem; color: #64748b;">[ Screen Preview Pending ]</div>
                        ${st.isLocked ? '<div class="lock-overlay">🔒 DEMO LOCK</div>' : ''}
                    </div>
                    <div class="station-meta">
                        <div>
                            <div class="station-title">${st.hostname}</div>
                            <div class="station-sub">${st.studentReg || st.assignedSeat || 'Demo Workstation'}</div>
                        </div>
                        <div class="status-dot" style="background: #0284c7;"></div>
                    </div>
                `;
                grid.appendChild(tile);
            });
        }

        function openModal(idx) {
            activeIdx = idx;
            const st = stations[idx];
            document.getElementById('modal-title').innerText = 'Student Screen Preview — ' + st.hostname + ' (' + (st.studentName || st.studentReg || 'Demo Student') + ')';
            document.getElementById('btn-modal-lock').innerText = st.isLocked ? '🔓 Unlock Station (Sim)' : '🔒 Lock Workstation (Sim)';
            document.getElementById('focus-modal').style.display = 'flex';

            const cvs = document.getElementById('stream-canvas');
            const ctx = cvs.getContext('2d');
            ctx.fillStyle = '#f8fafc';
            ctx.fillRect(0, 0, cvs.width, cvs.height);
            ctx.fillStyle = '#0f172a';
            ctx.font = '700 32px Inter, sans-serif';
            ctx.fillText('Student Screen Preview — ' + st.hostname, 80, 140);
            ctx.fillStyle = '#dc2626';
            ctx.font = '600 22px Inter, sans-serif';
            ctx.fillText('STATUS: SCREEN STREAMING UNAVAILABLE', 80, 200);
            ctx.fillStyle = '#64748b';
            ctx.font = '18px Inter, sans-serif';
            ctx.fillText('WebRTC screen streaming is planned for Phase 5. Remote agent socket transport is a Phase 1 target.', 80, 250);
        }

        function closeModal() {
            document.getElementById('focus-modal').style.display = 'none';
        }

        function toggleModalLock() {
            if (activeIdx >= 0 && activeIdx < stations.length) {
                stations[activeIdx].isLocked = !stations[activeIdx].isLocked;
                document.getElementById('btn-modal-lock').innerText = stations[activeIdx].isLocked ? '🔓 Unlock Station (Sim)' : '🔒 Lock Workstation (Sim)';
                renderGrid();
            }
        }

        function executeVeyon(action) {
            if (action === 'LOCK_ALL') {
                stations.forEach(s => s.isLocked = true);
                alert('Lock Command Simulation — Agent transport unavailable (Phase 1 target). Demo lock state applied to workstations.');
            } else if (action === 'UNLOCK_ALL') {
                stations.forEach(s => s.isLocked = false);
                alert('Unlock Command Simulation — Agent transport unavailable (Phase 1 target). Demo unlock state applied to workstations.');
            } else if (action === 'BROADCAST') {
                alert('Screen Broadcast Unavailable — WebRTC screen streaming is planned for Phase 5.');
            } else if (action === 'ENFORCE_RULES') {
                alert('Policy Enforcement Simulation — Security policy configured in memory. Remote policy enforcement is a Phase 1 target.');
            } else if (action === 'REBOOT_LAB') {
                if (confirm('Reboot all student workstations in this laboratory?')) {
                    alert('Reboot Command Simulation — Remote transport unavailable. Power management signals require persistent agent connection (Phase 1 target).');
                }
            }
            renderGrid();
        }

        function promptAnnouncement() {
            const msg = prompt('Enter instant announcement to broadcast to student screens:', 'Please pay attention to the front projector for demonstration.');
            if (msg) alert('Announcement Queued (Simulation) — Agent network transport is unattached (Phase 1 target).');
        }

        function promptRemoteUrl() {
            const url = prompt('Enter URL to remotely launch on student workstations:', 'https://classroom.google.com');
            if (url) alert('Remote URL Dispatch (Simulation) — Agent network transport is unattached (Phase 1 target).');
        }

        loadDevices();
    </script>
</body>
</html>)rawhtml";
}

// -------------------------------------------------------------------------------------------------
// 4. ADMIN PORTAL HTML (WHITE THEME)
// -------------------------------------------------------------------------------------------------
std::string WebPortalController::getAdminPortalHtml() {
    return R"rawhtml(<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>KMS Admin Portal - University Laboratory Management</title>
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link href="https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700;800&family=Outfit:wght@400;600;700;800&family=JetBrains+Mono:wght@400;500&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-base: #f8fafc;
            --bg-surface: #ffffff;
            --bg-card: #ffffff;
            --border: #e2e8f0;
            --accent-purple: #7c3aed;
            --accent-blue: #0d529c;
            --accent-green: #059669;
            --text-main: #0f172a;
            --text-muted: #64748b;
            --shadow-sm: 0 2px 8px rgba(0, 0, 0, 0.04);
        }
        * { box-sizing: border-box; margin: 0; padding: 0; }
        body {
            font-family: 'Inter', sans-serif;
            background: #f8fafc;
            color: var(--text-main);
            min-height: 100vh;
            display: flex;
            flex-direction: column;
        }
        header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            padding: 1.2rem 2.5rem;
            border-bottom: 1px solid var(--border);
            backdrop-filter: blur(16px);
            background: rgba(255, 255, 255, 0.95);
            box-shadow: var(--shadow-sm);
        }
        .brand { display: flex; align-items: center; gap: 0.8rem; }
        .brand h1 { font-family: 'Outfit', sans-serif; font-size: 1.25rem; font-weight: 700; color: var(--text-main); }
        .brand-badge {
            background: #ede9fe;
            color: var(--accent-purple);
            font-weight: 700;
            font-size: 0.75rem;
            padding: 0.2rem 0.6rem;
            border-radius: 6px;
        }
        .container {
            max-width: 1200px;
            margin: 2rem auto;
            padding: 0 2rem;
            width: 100%;
        }
        .tabs {
            display: flex;
            gap: 1rem;
            margin-bottom: 1.5rem;
            border-bottom: 1px solid var(--border);
            padding-bottom: 0.5rem;
        }
        .tab-btn {
            background: none; border: none; color: var(--text-muted); font-size: 0.95rem; font-weight: 600; padding: 0.6rem 1rem; cursor: pointer; border-radius: 8px; transition: all 0.2s;
        }
        .tab-btn.active { color: var(--accent-purple); background: #f3e8ff; }
        .card {
            background: var(--bg-card);
            border: 1px solid var(--border);
            border-radius: 18px;
            padding: 2rem;
            box-shadow: var(--shadow-sm);
        }
        .card-header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 1.5rem;
        }
        .btn-action {
            background: linear-gradient(135deg, var(--accent-purple), var(--accent-blue));
            color: #fff;
            border: none;
            padding: 0.6rem 1.2rem;
            border-radius: 8px;
            font-weight: 600;
            cursor: pointer;
        }
        table { width: 100%; border-collapse: collapse; text-align: left; }
        th { font-size: 0.8rem; text-transform: uppercase; color: var(--text-muted); padding: 0.8rem; border-bottom: 1px solid var(--border); }
        td { padding: 0.9rem 0.8rem; font-size: 0.9rem; border-bottom: 1px solid #f1f5f9; }
        .badge-role {
            padding: 0.2rem 0.6rem; border-radius: 50px; font-size: 0.75rem; font-weight: 700;
        }
        .badge-admin { background: #ede9fe; color: var(--accent-purple); }
        .badge-faculty { background: #dbeafe; color: var(--accent-blue); }
        .badge-student { background: #e0f2fe; color: #0284c7; }

        /* Modal Styles */
        .modal-bg {
            display: none; position: fixed; inset: 0; background: rgba(15, 23, 42, 0.6); backdrop-filter: blur(6px); z-index: 100; align-items: center; justify-content: center;
        }
        .modal-box {
            background: #ffffff; border: 1px solid var(--border); border-radius: 18px; width: 90%; max-width: 540px; padding: 1.8rem; box-shadow: 0 15px 35px rgba(0,0,0,0.1);
        }
        .form-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 1rem; margin-top: 1rem; }
        .form-group-full { grid-column: span 2; }
        .form-input {
            width: 100%; padding: 0.65rem 0.85rem; background: #f8fafc; border: 1px solid var(--border); border-radius: 8px; font-size: 0.88rem; outline: none; margin-top: 0.3rem;
        }
        .form-input:focus { border-color: var(--accent-purple); background: #ffffff; }
    </style>
</head>
<body>
    <header>
        <div class="brand">
            <h1>KMS University Admin Portal</h1>
            <span class="brand-badge">Administrator</span>
        </div>
        <div>
            <a href="/" style="color: var(--accent-blue); text-decoration: none; font-size: 0.85rem; font-weight: 600;">&larr; Hub</a>
        </div>
    </header>

    <main class="container">
        <div class="tabs">
            <button class="tab-btn active" onclick="switchTab('users')">👥 University Users</button>
            <button class="tab-btn" onclick="switchTab('classes')">🏫 Academic Classes</button>
            <button class="tab-btn" onclick="switchTab('devices')">🖥️ Device Registry</button>
            <button class="tab-btn" onclick="switchTab('audit')">🛡️ Audit Logs</button>
        </div>

        <div class="card" id="tab-users">
            <div class="card-header">
                <h2 style="font-family: 'Outfit', sans-serif; color: var(--text-main);">Faculty & Student Accounts</h2>
                <div style="display: flex; gap: 0.8rem;">
                    <button class="btn-action" onclick="openAddUserModal()">+ Add User</button>
                    <button class="btn-action" style="background: #f1f5f9; color: var(--text-main); border: 1px solid var(--border);" onclick="alert('Bulk CSV Upload: Use POST /api/v1/users/import to upload csv roster.')">📥 Bulk CSV Import</button>
                </div>
            </div>

            <table>
                <thead>
                    <tr>
                        <th>User ID</th>
                        <th>Full Name</th>
                        <th>Email / Username</th>
                        <th>Role</th>
                        <th>Department</th>
                        <th>Status</th>
                    </tr>
                </thead>
                <tbody id="users-tbody">
                    <tr>
                        <td colspan="6" style="text-align: center; color: var(--text-muted); padding: 1.5rem;">Loading university user accounts from API...</td>
                    </tr>
                </tbody>
            </table>
        </div>
    </main>

    <!-- Modal Form for Add User -->
    <div id="add-user-modal" class="modal-bg">
        <div class="modal-box">
            <div style="display: flex; justify-content: space-between; align-items: center; margin-bottom: 0.5rem;">
                <h3 style="font-family: 'Outfit', sans-serif; font-size: 1.3rem;">Create University Account</h3>
                <button style="background:none; border:none; font-size:1.5rem; cursor:pointer;" onclick="closeAddUserModal()">✕</button>
            </div>
            <form id="add-user-form" onsubmit="submitAddUser(event)">
                <div class="form-grid">
                    <div class="form-group-full">
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Full Name *</label>
                        <input type="text" id="add-fullName" class="form-input" required placeholder="e.g. Dr. Jane Smith">
                    </div>
                    <div>
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Email *</label>
                        <input type="email" id="add-email" class="form-input" required placeholder="janesmith@karunya.edu">
                    </div>
                    <div>
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Username</label>
                        <input type="text" id="add-username" class="form-input" placeholder="Defaults to email">
                    </div>
                    <div>
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Role *</label>
                        <select id="add-role" class="form-input" required>
                            <option value="Faculty">Faculty</option>
                            <option value="Student">Student</option>
                            <option value="Admin">Admin</option>
                        </select>
                    </div>
                    <div>
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Department</label>
                        <input type="text" id="add-department" class="form-input" placeholder="e.g. Computer Science">
                    </div>
                    <div>
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Reg Number (Student)</label>
                        <input type="text" id="add-regNo" class="form-input" placeholder="e.g. URK20CS001">
                    </div>
                    <div>
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Employee ID (Faculty)</label>
                        <input type="text" id="add-empId" class="form-input" placeholder="e.g. KUE1024">
                    </div>
                    <div class="form-group-full">
                        <label style="font-size:0.75rem; font-weight:600; text-transform:uppercase; color:var(--text-muted);">Initial Password (Optional)</label>
                        <input type="password" id="add-password" class="form-input" placeholder="Leave empty to auto-generate temporary password">
                    </div>
                </div>
                <div id="add-user-error" style="color:#dc2626; font-size:0.85rem; margin-top:1rem; display:none;"></div>
                <div style="display:flex; justify-content:flex-end; gap:0.8rem; margin-top:1.5rem;">
                    <button type="button" class="btn-action" style="background:#f1f5f9; color:var(--text-main); border:1px solid var(--border);" onclick="closeAddUserModal()">Cancel</button>
                    <button type="submit" class="btn-action">Create Account</button>
                </div>
            </form>
        </div>
    </div>

    <script>
        function switchTab(tab) {
            if (tab === 'users') loadUsers();
            else alert('Switched to ' + tab.toUpperCase() + ' Management.');
        }

        function openAddUserModal() {
            document.getElementById('add-user-form').reset();
            document.getElementById('add-user-error').style.display = 'none';
            document.getElementById('add-user-modal').style.display = 'flex';
        }

        function closeAddUserModal() {
            document.getElementById('add-user-modal').style.display = 'none';
        }

        function submitAddUser(e) {
            e.preventDefault();
            const token = localStorage.getItem('kms_token');
            const errBox = document.getElementById('add-user-error');
            errBox.style.display = 'none';

            const payload = {
                fullName: document.getElementById('add-fullName').value.trim(),
                email: document.getElementById('add-email').value.trim(),
                username: document.getElementById('add-username').value.trim(),
                role: document.getElementById('add-role').value,
                department: document.getElementById('add-department').value.trim(),
                registrationNumber: document.getElementById('add-regNo').value.trim(),
                employeeId: document.getElementById('add-empId').value.trim(),
                initialPassword: document.getElementById('add-password').value
            };

            fetch('/api/v1/users', {
                method: 'POST',
                headers: {
                    'Content-Type': 'application/json',
                    'Authorization': 'Bearer ' + token
                },
                body: JSON.stringify(payload)
            })
            .then(r => r.json().then(data => ({ status: r.status, body: data })))
            .then(({ status, body }) => {
                if (status === 200 && body.success) {
                    closeAddUserModal();
                    let msg = 'Account created successfully for ' + body.fullName + ' (' + body.email + ')';
                    if (body.temporaryPassword) {
                        msg += '\n\nAuto-Generated Temporary Password (save now): ' + body.temporaryPassword;
                    }
                    alert(msg);
                    loadUsers();
                } else {
                    errBox.innerText = body.message || 'Failed to create user account.';
                    errBox.style.display = 'block';
                }
            })
            .catch(() => {
                errBox.innerText = 'Network error while contacting server API.';
                errBox.style.display = 'block';
            });
        }

        function loadUsers() {
            const token = localStorage.getItem('kms_token');
            const tbody = document.getElementById('users-tbody');
            if (!tbody) return;

            if (!token) {
                tbody.innerHTML = '<tr><td colspan="6" style="text-align:center; color:#dc2626; padding:1.5rem;">Authentication token missing. Please sign in as Administrator.</td></tr>';
                return;
            }

            fetch('/api/v1/users', {
                headers: { 'Authorization': 'Bearer ' + token }
            })
            .then(r => r.json().then(data => ({ status: r.status, body: data })))
            .then(({ status, body }) => {
                if (status === 200 && body.users) {
                    if (body.users.length === 0) {
                        tbody.innerHTML = '<tr><td colspan="6" style="text-align:center; color:var(--text-muted); padding:1.5rem;">No user accounts found in database.</td></tr>';
                        return;
                    }
                    tbody.innerHTML = body.users.map(u => {
                        let badgeClass = 'badge-student';
                        if (u.role === 'Admin') badgeClass = 'badge-admin';
                        else if (u.role === 'Faculty') badgeClass = 'badge-faculty';
                        return `
                            <tr>
                                <td><code>${u.userId}</code></td>
                                <td><strong>${u.fullName || u.username}</strong></td>
                                <td>${u.email}</td>
                                <td><span class="badge-role ${badgeClass}">${u.role}</span></td>
                                <td>${u.department || u.registrationNumber || u.employeeId || 'General'}</td>
                                <td><span style="color: ${u.isActive ? 'var(--accent-green)' : '#dc2626'}; font-weight: 600;">● ${u.isActive ? 'Active' : 'Inactive'}</span></td>
                            </tr>
                        `;
                    }).join('');
                } else {
                    tbody.innerHTML = `<tr><td colspan="6" style="text-align:center; color:#dc2626; padding:1.5rem;">${body.message || 'Failed to load user accounts.'}</td></tr>`;
                }
            })
            .catch(() => {
                tbody.innerHTML = '<tr><td colspan="6" style="text-align:center; color:#dc2626; padding:1.5rem;">Database or API service unavailable.</td></tr>';
            });
        }

        document.addEventListener('DOMContentLoaded', loadUsers);
    </script>
</body>
</html>)rawhtml";
}

// -------------------------------------------------------------------------------------------------
// 5. LOGIN PORTAL HTML (WHITE THEME)
// -------------------------------------------------------------------------------------------------
std::string WebPortalController::getLoginPortalHtml() {
    return R"rawhtml(<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>KMS Portal Sign In - Karunya Monitoring System</title>
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link href="https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700;800&family=Outfit:wght@400;600;700;800&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-base: #f8fafc;
            --bg-card: #ffffff;
            --border: #e2e8f0;
            --accent-blue: #0d529c;
            --accent-blue-light: #2563eb;
            --accent-cyan: #0284c7;
            --text-main: #0f172a;
            --text-muted: #64748b;
            --shadow-md: 0 15px 35px rgba(0, 0, 0, 0.08);
        }
        * { box-sizing: border-box; margin: 0; padding: 0; }
        body {
            font-family: 'Inter', sans-serif;
            background: linear-gradient(135deg, #f8fafc 0%, #eff6ff 50%, #e0f2fe 100%);
            color: var(--text-main);
            min-height: 100vh;
            display: flex;
            align-items: center;
            justify-content: center;
            padding: 1.5rem;
        }
        .login-card {
            background: var(--bg-card);
            border: 1px solid var(--border);
            border-radius: 24px;
            width: 100%;
            max-width: 440px;
            padding: 2.8rem 2.2rem;
            box-shadow: var(--shadow-md);
            text-align: center;
        }
        .brand-logo {
            width: 58px;
            height: 58px;
            background: linear-gradient(135deg, var(--accent-blue), var(--accent-blue-light));
            border-radius: 16px;
            display: flex;
            align-items: center;
            justify-content: center;
            font-family: 'Outfit', sans-serif;
            font-weight: 800;
            font-size: 1.8rem;
            color: #fff;
            margin: 0 auto 1.5rem;
            box-shadow: 0 4px 14px rgba(13, 82, 156, 0.25);
        }
        .login-card h2 { font-family: 'Outfit', sans-serif; font-size: 1.6rem; font-weight: 700; color: var(--text-main); margin-bottom: 0.4rem; }
        .login-card p { font-size: 0.85rem; color: var(--text-muted); margin-bottom: 2rem; }
        .form-group { text-align: left; margin-bottom: 1.2rem; }
        .form-group label { display: block; font-size: 0.8rem; font-weight: 600; color: var(--text-muted); margin-bottom: 0.4rem; text-transform: uppercase; letter-spacing: 0.04em; }
        .form-input {
            width: 100%;
            padding: 0.85rem 1.1rem;
            background: #f8fafc;
            border: 1px solid var(--border);
            border-radius: 10px;
            color: var(--text-main);
            font-size: 0.95rem;
            outline: none;
            transition: all 0.2s;
        }
        .form-input:focus { border-color: var(--accent-blue); background: #ffffff; box-shadow: 0 0 0 3px rgba(13, 82, 156, 0.1); }
        .btn-submit {
            width: 100%;
            padding: 0.9rem;
            background: linear-gradient(135deg, var(--accent-blue), var(--accent-blue-light));
            color: #fff;
            border: none;
            border-radius: 10px;
            font-size: 1rem;
            font-weight: 700;
            cursor: pointer;
            margin-top: 1rem;
            box-shadow: 0 4px 15px rgba(13, 82, 156, 0.25);
            transition: all 0.2s;
        }
        .btn-submit:hover { transform: translateY(-2px); box-shadow: 0 6px 20px rgba(13, 82, 156, 0.4); }
        .error-msg { color: #dc2626; font-size: 0.85rem; margin-top: 1rem; display: none; }
    </style>
</head>
<body>
    <div class="login-card">
        <div class="brand-logo">K</div>
        <h2>Sign In to KMS</h2>
        <p>Karunya University Laboratory Authentication</p>

        <form id="login-form" onsubmit="handleLogin(event)">
            <div class="form-group">
                <label for="username">Email / Student ID</label>
                <input type="text" id="username" class="form-input" placeholder="e.g. faculty@karunya.edu" required>
            </div>
            <div class="form-group">
                <label for="password">Password</label>
                <input type="password" id="password" class="form-input" placeholder="••••••••" required>
            </div>
            <button type="submit" id="btn-login-submit" class="btn-submit">Sign In &rarr;</button>
            <div id="error-box" class="error-msg"></div>
        </form>

        <div style="margin-top: 2rem;">
            <a href="/" style="color: var(--accent-blue); text-decoration: none; font-size: 0.85rem; font-weight: 600;">&larr; Return to University Hub</a>
        </div>
    </div>

    <script>
        function handleLogin(e) {
            e.preventDefault();
            const u = document.getElementById('username').value.trim();
            const p = document.getElementById('password').value;
            const errBox = document.getElementById('error-box');
            errBox.style.display = 'none';

            fetch('/api/v1/auth/login', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ email: u, password: p })
            })
            .then(r => r.json().then(data => ({ status: r.status, body: data })))
            .then(({ status, body }) => {
                if (status === 200 && body.token) {
                    localStorage.setItem('kms_token', body.token);
                    localStorage.setItem('kms_role', body.role);
                    localStorage.setItem('kms_userId', body.userId);
                    localStorage.setItem('kms_username', body.username);
                    localStorage.setItem('kms_fullName', body.fullName);

                    if (body.role === 'Student') window.location.href = '/student';
                    else if (body.role === 'Faculty') window.location.href = '/faculty';
                    else if (body.role === 'Admin') window.location.href = '/admin';
                    else window.location.href = '/';
                } else {
                    errBox.innerText = body.message || 'Authentication failed. Please check credentials.';
                    errBox.style.display = 'block';
                }
            })
            .catch(() => {
                errBox.innerText = 'Unable to connect to authentication server API.';
                errBox.style.display = 'block';
            });
        }
    </script>
</body>
</html>)rawhtml";
}

} // namespace kms::server::http

