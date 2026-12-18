//go:build axis_embed

package tunnel

import (
	_ "embed"
	"strings"
)

// 构建脚本（platforms/macos/vendor/fetch-axis.sh）按固定版本 + sha256 拉取 axis-tun 放到 axisbin/，
// 再以 axis_embed 标签编译 daemon。此版本是独立更新前的基线。
//
//go:embed axisbin/axis-tun-darwin-arm64
var axisBinary []byte

//go:embed axisbin/VERSION
var axisVersion string

func axisEmbedded() []byte        { return axisBinary }
func axisEmbeddedVersion() string { return strings.TrimSpace(axisVersion) }

//go:embed axisbin/axis
var meshCLI []byte

//go:embed axisbin/axis-mesh
var meshEngine []byte

//go:embed axisbin/MESH_VERSION
var meshVersion string
