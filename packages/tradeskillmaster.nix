{
  lib,
  appimageTools,
  fetchurl,
  makeWrapper,
}:
let
  pname = "tradeskillmaster";
  version = "1.0.11";
  src = fetchurl {
    url = "https://tsm-desktop-app-builds-production.nyc3.cdn.digitaloceanspaces.com/versions/${version}/TradeSkillMaster.AppImage";
    hash = "sha256-1StxZs7Dheb1kqe8AI5/QpvtySHFvNXk1L/PJS4zu4Y=";
  };
  contents = appimageTools.extractType2 { inherit pname version src; };
in
appimageTools.wrapType2 {
  inherit pname version src;
  nativeBuildInputs = [ makeWrapper ];
  extraInstallCommands = ''
    # KDE's legacy wallet API hangs on this workstation. Keep credentials in
    # the active Secret Service instead, without falling back to plaintext.
    wrapProgram $out/bin/tradeskillmaster --add-flags --password-store=gnome-libsecret
    install -Dm444 ${contents}/TradeSkillMaster.desktop $out/share/applications/TradeSkillMaster.desktop
    substituteInPlace $out/share/applications/TradeSkillMaster.desktop \
      --replace-fail 'Exec=AppRun --no-sandbox %U' 'Exec=tradeskillmaster %U'
    install -Dm444 ${contents}/tradeskillmaster.png $out/share/icons/hicolor/512x512/apps/tradeskillmaster.png
  '';
  meta = {
    description = "TradeSkillMaster desktop companion for WoW auction data and addon updates";
    homepage = "https://tradeskillmaster.com/download";
    license = lib.licenses.unfree;
    mainProgram = "tradeskillmaster";
    platforms = [ "x86_64-linux" ];
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
  };
}
