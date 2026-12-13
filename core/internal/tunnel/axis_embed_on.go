//go:build axis_embed

package tunnel

import (
	_ "embed"
	"strings"
)

// 构建脚本（platforms/macos/vendor/fetch-axis.sh）按固定版本 + sha256 拉取 axis-tun 放到 axisbin/，
// 再以 axis_embed 标签编译 daemon。root 只执行自己释放到 root 专属目录的这一份。
//
//go:embed axisbin/axis-tun-darwin-arm64
var axisBinary []byte

//go:embed axisbin/VERSION
var axisVersion string

func axisEmbedded() []byte        { return axisBinary }
func axisEmbeddedVersion() string { return strings.TrimSpace(axisVersion) }
