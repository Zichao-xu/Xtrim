// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The same Flutter desktop client as macOS, with a Windows system tray
// and a local, restricted bridge to the installed C program.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Win32;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;
using Map = System.Collections.Generic.Dictionary<string,object>;

sealed class Xtrim : Form {
    const string Origin = "https://xtrim.invalid/";
    const string Page = Origin + "index.html";
    static readonly string Root = AppDomain.CurrentDomain.BaseDirectory;
    static readonly string Installed = Path.Combine(Root, "bin");
    static readonly string Program = Path.Combine(Installed, "xtrim.exe");
    static readonly bool Chinese = System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh";
    static readonly Encoding Utf8 = new UTF8Encoding(false);
    readonly RegistryKey prefs = Registry.CurrentUser.CreateSubKey(@"Software\Xtrim\Desktop");
    readonly JavaScriptSerializer json = new JavaScriptSerializer { MaxJsonLength = 16*1024*1024 };
    readonly WebView2 browser = new WebView2 { Dock = DockStyle.Fill, AllowExternalDrop = false };
    readonly NotifyIcon tray = new NotifyIcon { Text = "Xtrim" };
    readonly Dictionary<int, Process> active = new Dictionary<int, Process>();
    bool quit;
    static string T(string zh, string en) { return Chinese ? zh : en; }

    [STAThread]
    static void Main() {
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        if (!Environment.Is64BitProcess || !File.Exists(Program)) {
            MessageBox.Show(T("请重新运行 Xtrim 通用安装向导。", "Run the Xtrim universal installer again."), "Xtrim");
            return;
        }
        using (var window = new Xtrim()) Application.Run(window);
    }

    Xtrim() {
        Text = "Xtrim";
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
        ClientSize = new Size(920, 600);
        MinimumSize = new Size(780, 520);
        StartPosition = FormStartPosition.CenterScreen;
        Controls.Add(browser);
        tray.Icon = Icon;
        tray.DoubleClick += delegate { Reveal(); };
        FormClosing += delegate(object sender, FormClosingEventArgs e) {
            if (!quit && tray.Visible && e.CloseReason == CloseReason.UserClosing) {
                e.Cancel = true;
                Hide();
            }
        };
        FormClosed += delegate {
            foreach (var child in active.Values) Stop(child);
            tray.Dispose();
            prefs.Dispose();
        };
        Shown += Start;
    }

    async void Start(object sender, EventArgs e) {
        try {
            CoreWebView2Environment.SetLoaderDllFolderPath(Installed);
            var profile = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Xtrim","View");
            var env = await CoreWebView2Environment.CreateAsync(null, profile, null);
            await browser.EnsureCoreWebView2Async(env);
            var web = browser.CoreWebView2;
            web.Settings.AreDevToolsEnabled = false;
            web.Settings.AreDefaultContextMenusEnabled = false;
            web.Settings.AreBrowserAcceleratorKeysEnabled = false;
            web.Settings.IsPasswordAutosaveEnabled = false;
            web.Settings.IsGeneralAutofillEnabled = false;
            web.Settings.AreHostObjectsAllowed = false;
            web.Settings.IsStatusBarEnabled = false;
            web.Settings.IsZoomControlEnabled = false;
            web.NewWindowRequested += (o,a) => a.Handled = true;
            web.NavigationStarting += (o,a) => a.Cancel = !LocalPage(a.Uri);
            web.FrameNavigationStarting += (o,a) => a.Cancel =
                a.Uri != Origin+"assets/assets/motion/register.html" &&
                a.Uri != Origin+"assets/assets/motion/accord.html";
            web.DownloadStarting += (o,a) => a.Cancel = true;
            web.SetVirtualHostNameToFolderMapping("xtrim.invalid", Path.Combine(Root,"ui"), CoreWebView2HostResourceAccessKind.Deny);
            // Restrict fallback reads to system fonts selected here. A remote
            // member name can contain glyphs outside the bundled Chinese font.
            web.AddWebResourceRequestedFilter("https://fonts.xtrim.invalid/*", CoreWebView2WebResourceContext.All);
            web.WebResourceRequested += (o,a) => {
                string uri = a.Request.Uri;
                if (!uri.StartsWith("https://fonts.xtrim.invalid/",StringComparison.Ordinal)) return;
                string fonts = Environment.GetFolderPath(Environment.SpecialFolder.Fonts);
                string file = uri.Contains("emoji") ? "seguiemj.ttf" : "segoeui.ttf";
                string path = Path.Combine(fonts,file);
                if (!File.Exists(path)) path = Path.Combine(Root,"ui","assets","fonts","NotoSansSC.ttf");
                a.Response = env.CreateWebResourceResponse(File.OpenRead(path),200,"OK","Content-Type: font/ttf\r\nAccess-Control-Allow-Origin: https://xtrim.invalid");
            };
            web.WebMessageReceived += Request;
            web.Navigate(Page);
        } catch (Exception) {
            MessageBox.Show(T("无法打开界面。请安装 Microsoft Edge WebView2 运行时后重试。","Install Microsoft Edge WebView2 Runtime and try again."),Text);
            Close();
        }
    }

    void Reveal() { Show(); WindowState = FormWindowState.Normal; Activate(); }
    void Send(params object[] values) {
        if (!IsDisposed && !Disposing) browser.CoreWebView2.PostWebMessageAsString(json.Serialize(values));
    }

    void MenuFor(Map state) {
        var menu = new ContextMenuStrip();
        menu.Items.Add((string)state["title"]).Enabled = false;
        if (state.ContainsKey("toggle"))
            menu.Items.Add((string)state["toggle"],null,delegate { Send("toggle"); });
        var devices = (System.Collections.IList)state["devices"];
        if (devices.Count > 0) {
            menu.Items.Add(new ToolStripSeparator());
            menu.Items.Add((string)state["copy"]).Enabled = false;
            foreach (Map peer in devices) {
                string ip = (string)peer["ip"];
                menu.Items.Add(((string)peer["name"]).Replace("&","&&")+"  "+ip,null,delegate {
                    try { Clipboard.SetText(ip); } catch (System.Runtime.InteropServices.ExternalException) {}
                });
            }
        }
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add((string)state["open"],null,delegate { Reveal(); });
        menu.Items.Add((string)state["quit"],null,delegate { quit=true; Close(); });
        var previous = tray.ContextMenuStrip;
        if (previous != null && previous.Visible) { menu.Dispose(); return; }
        tray.ContextMenuStrip = menu;
        if (previous != null) previous.Dispose();
        tray.Visible = true;
    }

    static object Reply(int code, string text) { return new { code, text }; }
    static void Stop(Process p) {
        try { if (!p.HasExited) p.Kill(); }
        catch (InvalidOperationException) {} catch (System.ComponentModel.Win32Exception) {}
    }

    async Task<object> Execute(Map args) {
        var verb = (string)args["verb"];
        var id = (int)args["id"];
        var secret = (string)args["secret"];
        if (!File.Exists(Program)) return Reply(1,"");
        if (secret.IndexOfAny(new[]{'\r','\n','\0'})>=0 ||
            !Regex.IsMatch(verb,@"\A(state|create|join|invite|up|down|exit off|(exit|revoke) [0-9]{1,3}(\.[0-9]{1,3}){3})\z"))
            return Reply(1,"");
        bool invite=verb=="invite";
        string command=invite ? "mesh invite 600" : verb.StartsWith("revoke ") ? "mesh "+verb : verb;
        var start = new ProcessStartInfo(Program,command) {
            WorkingDirectory=Installed, UseShellExecute=false, CreateNoWindow=true,
            RedirectStandardInput=true, RedirectStandardOutput=true, RedirectStandardError=true,
            StandardOutputEncoding=Utf8, StandardErrorEncoding=Utf8
        };
        using (var child = Process.Start(start)) {
            active.Add(id,child);
            try {
                var errors = child.StandardError.ReadToEndAsync();
                if (secret.Length>0) {
                    var bytes=Utf8.GetBytes(secret+"\n");
                    await child.StandardInput.BaseStream.WriteAsync(bytes,0,bytes.Length);
                    Array.Clear(bytes,0,bytes.Length);
                }
                child.StandardInput.Close();
                var text = new StringBuilder();
                string line;
                while ((line=await child.StandardOutput.ReadLineAsync())!=null) {
                    if (invite) Send("line",id,line);
                    else text.AppendLine(line);
                }
                var err=await errors;
                await Task.Run((Action)child.WaitForExit);
                return Reply(child.ExitCode,child.ExitCode==0 ? text.ToString() : err);
            } finally { active.Remove(id); Stop(child); }
        }
    }

    static bool LocalPage(string uri) {
        return uri == Page || uri.StartsWith(Page + "#",StringComparison.Ordinal);
    }

    async void Request(object sender, CoreWebView2WebMessageReceivedEventArgs e) {
        if (!LocalPage(e.Source)) return;
        int id=0;
        string method=null;
        object result=null;
        try {
            var request=json.Deserialize<object[]>(e.TryGetWebMessageAsString());
            id=(int)request[0];
            method=(string)request[1];
            var a=request[2] as Map;
            string key=a!=null && a.ContainsKey("key") ? (string)a["key"] : null;
            switch (method) {
                case "execute": result=await Execute(a); break;
                case "stop":
                    Process child;
                    if (active.TryGetValue((int)request[2],out child)) Stop(child);
                    break;
                case "version": result=Release.Version; break;
                case "computer": result=Environment.MachineName; break;
                case "background":
                    if (request[2] is string) prefs.SetValue("background",(string)request[2]);
                    else result=(string)prefs.GetValue("background","original");
                    break;
                case "plain":
                    if (request[2] is bool) prefs.SetValue("plain",(bool)request[2]?1:0);
                    else result=(int)prefs.GetValue("plain",0)!=0;
                    break;
                case "names":
                    var names=new Map();
                    foreach (string name in prefs.GetValueNames())
                        if (name.StartsWith("device:")) names[name.Substring(7)]=prefs.GetValue(name);
                    result=names;
                    break;
                case "rename":
                    if (a["value"]==null) prefs.DeleteValue("device:"+key,false);
                    else prefs.SetValue("device:"+key,(string)a["value"]);
                    break;
                case "keep":
                    prefs.SetValue("network:"+key,ProtectedData.Protect(Utf8.GetBytes((string)a["value"]),null,DataProtectionScope.CurrentUser));
                    result=true;
                    break;
                case "secret":
                    var stored=prefs.GetValue("network:"+key) as byte[];
                    if (stored!=null) result=Utf8.GetString(ProtectedData.Unprotect(stored,null,DataProtectionScope.CurrentUser));
                    break;
                case "menu": MenuFor(a); break;
                case "exitAlert": tray.ShowBalloonTip(5000,(string)a["title"],(string)a["body"],ToolTipIcon.Warning); break;
                case "clearExitAlert": tray.Visible=false; tray.Visible=true; break;
            }
        } catch (Exception) {
            if (method=="execute") result=Reply(1,T("操作未完成，请检查安装和系统权限。","Check the installation and Windows permissions."));
        }
        if (!IsDisposed && !Disposing) Send(id,result);
    }
}
