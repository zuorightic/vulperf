# SystemC installation used by the SystemC/Verilator flows.
# Override SYSTEMC_HOME before sourcing this file when using another prefix.
export SYSTEMC_HOME="${SYSTEMC_HOME:-/opt/systemc-3.0.2}"

# Keep the script safe with `set -u` and avoid adding duplicate entries when
# it is sourced more than once in an interactive shell or build script.
_sc_prepend_path() {
    local _sc_var="$1" _sc_entry="$2" _sc_value
    eval "_sc_value=\${${_sc_var}:-}"
    case ":${_sc_value}:" in
        *":${_sc_entry}:"*) ;;
        *) eval "export ${_sc_var}=\"${_sc_entry}${_sc_value:+:${_sc_value}}\"" ;;
    esac
}

_sc_prepend_path CMAKE_PREFIX_PATH "${SYSTEMC_HOME}"
_sc_prepend_path LD_LIBRARY_PATH "${SYSTEMC_HOME}/lib"
_sc_prepend_path LD_LIBRARY_PATH "${SYSTEMC_HOME}/lib64"
unset -f _sc_prepend_path
