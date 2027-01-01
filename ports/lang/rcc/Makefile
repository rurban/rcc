PORTNAME=	rcc
DISTVERSION=	1.2.6
CATEGORIES=	lang devel
MASTER_SITES=	https://github.com/rurban/rcc/releases/download/v${DISTVERSION}/
DISTNAME=	${PORTNAME}-${DISTVERSION}-src

MAINTAINER=	reini.urban@gmail.com
COMMENT=	Small, fast C23 compiler with its own assembler and linker
WWW=		https://github.com/rurban/rcc

LICENSE=	LGPL21+
LICENSE_FILE=	${WRKSRC}/LICENSE

ONLY_FOR_ARCHS=	amd64
ONLY_FOR_ARCHS_REASON=	the code generator supports only x86-64 on FreeBSD

USES=		gmake perl5 tar:xz
USE_PERL5=	build

MAKE_ARGS=	CC="${CC}" \
		DOCDIR=${DOCSDIR} \
		HAVE_LIBDWARF=0 \
		INCDIR=${PREFIX}/lib/rcc/include \
		LDFLAGS="${LDFLAGS}" \
		PORT_CFLAGS="${CFLAGS}" \
		PREFIX=${PREFIX} \
		VERSION=v${DISTVERSION}

PORTDOCS=	*

OPTIONS_DEFINE=	DOCS

post-patch:
	${REINPLACE_CMD} \
		-e 's/^CFLAGS = -std=c11 -Wall -Wextra -O3 -g -Isrc$$/CFLAGS = -std=c11 -Wall -Wextra -Isrc $$(PORT_CFLAGS)/' \
		${WRKSRC}/Makefile

post-install:
	${STRIP_CMD} ${STAGEDIR}${PREFIX}/bin/rcc \
		${STAGEDIR}${PREFIX}/lib/rcc/rcc_lib.so.1
	${RM} ${STAGEDIR}${DOCSDIR}/LICENSE

post-install-DOCS-off:
	${RM} -r ${STAGEDIR}${DOCSDIR}

# The tinycc and c-testsuite submodules are not in the release tarball.
# The compliance tests compare with the system compiler.
do-test:
	cd ${WRKSRC} && ./run_tests ./rcc --unit-tests --parallel
	cd ${WRKSRC} && ${SETENV} GCC_FOR_TESTS="$$(command -v ${CC})" \
		./run_tests ./rcc --compliance --parallel
	cd ${WRKSRC} && ${SETENV} NO_NETWORK=1 ./test/test-link.sh ./rcc

.include <bsd.port.mk>
